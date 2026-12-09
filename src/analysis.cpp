#include "analysis.h"

#include "database.h"
#include "pe_info.h"

#include <cstdio>
#include <fstream>

namespace {

struct SourceName { Source s; const char* name; };
constexpr SourceName kSources[] = {
    {Source::Header, "pe"}, {Source::PeEntry, "entry"}, {Source::Export, "export"}, {Source::CallXref, "call"},
    {Source::PrologueScan, "prologue"}, {Source::PointerScan, "pointer"}, {Source::User, "user"},
};

struct KindName { RangeKind k; const char* name; };
constexpr KindName kKinds[] = {
    {RangeKind::Code, "code"}, {RangeKind::Data, "data"},
    {RangeKind::String, "string"}, {RangeKind::JumpTable, "jtab"},
};

Source parseSource(const std::string& s) {
    for (auto& e : kSources) if (s == e.name) return e.s;
    return Source::User;
}

RangeKind parseKind(const std::string& s) {
    for (auto& e : kKinds) if (s == e.name) return e.k;
    return RangeKind::Code;
}

constexpr int kSchemaVersion = 1;

constexpr const char* kSchema = R"sql(
CREATE TABLE IF NOT EXISTS meta  (key TEXT PRIMARY KEY, value TEXT NOT NULL);
CREATE TABLE IF NOT EXISTS func  (rva INTEGER PRIMARY KEY, name TEXT NOT NULL, src TEXT NOT NULL);
CREATE TABLE IF NOT EXISTS range (start_rva INTEGER PRIMARY KEY, end_rva INTEGER NOT NULL,
                                  kind TEXT NOT NULL, src TEXT NOT NULL);
CREATE TABLE IF NOT EXISTS label (rva INTEGER PRIMARY KEY, text TEXT NOT NULL);
CREATE TABLE IF NOT EXISTS note  (rva INTEGER PRIMARY KEY, text TEXT NOT NULL);
)sql";

std::string hex16(std::uint64_t v) {
    char buf[32];
    std::snprintf(buf, sizeof buf, "%016llx", static_cast<unsigned long long>(v));
    return buf;
}

}  // namespace

const char* toString(Source s) {
    for (auto& e : kSources) if (e.s == s) return e.name;
    return "user";
}

const char* toString(RangeKind k) {
    for (auto& e : kKinds) if (e.k == k) return e.name;
    return "code";
}

std::filesystem::path Analysis::sidecarPath(const std::filesystem::path& binary) {
    auto p = binary;
    p += ".punger";
    return p;
}

std::optional<std::uint64_t> Analysis::hashFile(const std::filesystem::path& file) {
    std::ifstream in(file, std::ios::binary);
    if (!in) return std::nullopt;
    std::uint64_t h = 0xcbf29ce484222325ull;
    char buf[1 << 16];
    while (in.read(buf, sizeof buf) || in.gcount() > 0) {
        for (std::streamsize i = 0; i < in.gcount(); ++i) {
            h ^= static_cast<unsigned char>(buf[i]);
            h *= 0x100000001b3ull;
        }
    }
    return h;
}

bool Analysis::bindTo(const std::filesystem::path& binary) {
    std::error_code ec;
    auto size = std::filesystem::file_size(binary, ec);
    auto hash = hashFile(binary);
    if (ec || !hash) return false;
    binarySize_ = size;
    binaryHash_ = *hash;
    bound_ = true;
    return true;
}

bool Analysis::matches(const std::filesystem::path& binary) const {
    if (!bound_) return false;
    std::error_code ec;
    auto size = std::filesystem::file_size(binary, ec);
    if (ec || size != binarySize_) return false;
    auto hash = hashFile(binary);
    return hash && *hash == binaryHash_;
}

// ---- seeding ----

void Analysis::seedFromPe(const PeInfo& pe) {
    constexpr std::uint32_t kExecutable = 0x20000000, kCode = 0x00000020;
    imageBase = pe.imageBase();

    auto isExecutable = [&](std::uint32_t rva) {
        for (const SectionInfo& sec : pe.sections()) {
            std::uint32_t size = sec.virtualSize ? sec.virtualSize : sec.rawSize;
            if (rva >= sec.virtualAddress && rva - sec.virtualAddress < size)
                return (sec.characteristics & (kExecutable | kCode)) != 0;
        }
        return false;
    };

    for (const SectionInfo& sec : pe.sections()) {
        std::uint32_t size = sec.virtualSize ? sec.virtualSize : sec.rawSize;
        if (size == 0) continue;
        bool code = (sec.characteristics & (kExecutable | kCode)) != 0;
        addRange(sec.virtualAddress, sec.virtualAddress + size, code ? RangeKind::Code : RangeKind::Data,
                 Source::Header);
    }

    if (pe.entryPointRva() != 0 && isExecutable(pe.entryPointRva()))
        addFunction(pe.entryPointRva(), Source::PeEntry, "entry_point");

    for (const ExportedFunction& e : pe.exports()) {
        // Forwarders have no code here; exported data is not a function.
        if (e.rva == 0 || !e.forwarder.empty() || !isExecutable(e.rva)) continue;
        addFunction(e.rva, Source::Export, e.name.empty() ? "ordinal_" + std::to_string(e.ordinal) : e.name);
    }
}

// ---- functions ----

bool Analysis::addFunction(std::uint32_t rva, Source source, const std::string& name) {
    auto it = functions_.find(rva);
    if (it != functions_.end()) {
        if (it->second.source == Source::User && source != Source::User) return false;
        // Keep an existing name unless a new one is given.
        Function f{rva, name.empty() ? it->second.name : name, source};
        it->second = f;
        return true;
    }
    functions_[rva] = Function{rva, name, source};
    return true;
}

bool Analysis::removeFunction(std::uint32_t rva) { return functions_.erase(rva) > 0; }

const Function* Analysis::functionAt(std::uint32_t rva) const {
    auto it = functions_.find(rva);
    return it == functions_.end() ? nullptr : &it->second;
}

const Function* Analysis::functionContaining(std::uint32_t rva) const {
    auto it = functions_.upper_bound(rva);
    if (it == functions_.begin()) return nullptr;
    return &std::prev(it)->second;
}

// ---- ranges ----

bool Analysis::addRange(std::uint32_t start, std::uint32_t end, RangeKind kind, Source source) {
    if (end <= start) return false;

    // First range that could overlap: the one before the first start >= `start` may reach into us.
    auto first = ranges_.lower_bound(start);
    if (first != ranges_.begin() && std::prev(first)->second.end > start) --first;

    std::vector<Range> remnants;
    auto it = first;
    for (; it != ranges_.end() && it->second.start < end; ++it) {
        const Range& r = it->second;
        if (source != Source::User && r.source == Source::User) return false;
        if (r.start < start) remnants.push_back({r.start, start, r.kind, r.source});
        if (r.end > end) remnants.push_back({end, r.end, r.kind, r.source});
    }
    ranges_.erase(first, it);
    for (auto& r : remnants) ranges_[r.start] = r;
    ranges_[start] = Range{start, end, kind, source};
    return true;
}

const Range* Analysis::rangeAt(std::uint32_t rva) const {
    auto it = ranges_.upper_bound(rva);
    if (it == ranges_.begin()) return nullptr;
    --it;
    return rva < it->second.end ? &it->second : nullptr;
}

std::vector<Range> Analysis::ranges() const {
    std::vector<Range> out;
    out.reserve(ranges_.size());
    for (auto& [_, r] : ranges_) out.push_back(r);
    return out;
}

// ---- labels and notes ----

void Analysis::setLabel(std::uint32_t rva, const std::string& text) {
    if (text.empty()) labels_.erase(rva); else labels_[rva] = text;
}

void Analysis::setNote(std::uint32_t rva, const std::string& text) {
    if (text.empty()) notes_.erase(rva); else notes_[rva] = text;
}

const std::string* Analysis::labelAt(std::uint32_t rva) const {
    auto it = labels_.find(rva);
    return it == labels_.end() ? nullptr : &it->second;
}

const std::string* Analysis::noteAt(std::uint32_t rva) const {
    auto it = notes_.find(rva);
    return it == notes_.end() ? nullptr : &it->second;
}

// ---- storage (SQLite) ----

bool Analysis::save(const std::filesystem::path& path) const {
    Database db;
    if (!db.open(path) || !db.exec(kSchema)) {
        // Not a database (e.g. a file from an older version): start over.
        db.close();
        std::error_code ec;
        std::filesystem::remove(path, ec);
        if (!db.open(path) || !db.exec(kSchema)) return false;
    }

    Transaction tx(db);
    if (!tx.active()) return false;
    if (!db.exec("DELETE FROM meta; DELETE FROM func; DELETE FROM range; "
                 "DELETE FROM label; DELETE FROM note;"))
        return false;

    auto setMeta = [&](const char* key, const std::string& value) {
        auto st = db.prepare("INSERT INTO meta(key, value) VALUES(?, ?)");
        st.bindText(0, key);
        st.bindText(1, value);
        return st.run();
    };
    if (!setMeta("version", std::to_string(kSchemaVersion))) return false;
    if (bound_ && (!setMeta("size", std::to_string(binarySize_)) || !setMeta("hash", hex16(binaryHash_))))
        return false;
    if (!setMeta("image_base", std::to_string(imageBase))) return false;

    auto fn = db.prepare("INSERT INTO func(rva, name, src) VALUES(?, ?, ?)");
    for (auto& [rva, f] : functions_) {
        fn.reset();
        fn.bindInt(0, rva);
        fn.bindText(1, f.name);
        fn.bindText(2, toString(f.source));
        if (!fn.run()) return false;
    }
    auto rg = db.prepare("INSERT INTO range(start_rva, end_rva, kind, src) VALUES(?, ?, ?, ?)");
    for (auto& [start, r] : ranges_) {
        rg.reset();
        rg.bindInt(0, start);
        rg.bindInt(1, r.end);
        rg.bindText(2, toString(r.kind));
        rg.bindText(3, toString(r.source));
        if (!rg.run()) return false;
    }
    auto saveText = [&](const char* sql, const std::map<std::uint32_t, std::string>& m) {
        auto st = db.prepare(sql);
        for (auto& [rva, text] : m) {
            st.reset();
            st.bindInt(0, rva);
            st.bindText(1, text);
            if (!st.run()) return false;
        }
        return true;
    };
    if (!saveText("INSERT INTO label(rva, text) VALUES(?, ?)", labels_) ||
        !saveText("INSERT INTO note(rva, text) VALUES(?, ?)", notes_))
        return false;

    return tx.commit();
}

std::optional<Analysis> Analysis::load(const std::filesystem::path& path, std::string& error) {
    std::error_code ec;
    if (!std::filesystem::exists(path, ec)) { error = "cannot open " + path.string(); return std::nullopt; }

    Database db;
    if (!db.open(path)) { error = db.error(); return std::nullopt; }

    Analysis a;
    {
        auto st = db.prepare("SELECT key, value FROM meta");
        if (!st.valid()) { error = "not a punger analysis file"; return std::nullopt; }
        bool haveVersion = false, haveSize = false, haveHash = false;
        while (st.step()) {
            const std::string key = st.columnText(0), value = st.columnText(1);
            try {
                if (key == "version") { haveVersion = true; if (std::stoi(value) > kSchemaVersion) { error = "analysis file is from a newer version"; return std::nullopt; } }
                else if (key == "size") { a.binarySize_ = std::stoull(value); haveSize = true; }
                else if (key == "hash") { a.binaryHash_ = std::stoull(value, nullptr, 16); haveHash = true; }
                else if (key == "image_base") a.imageBase = std::stoull(value);
            } catch (...) {
                error = "damaged analysis file";
                return std::nullopt;
            }
        }
        if (!haveVersion) { error = "not a punger analysis file"; return std::nullopt; }
        a.bound_ = haveSize && haveHash;
    }

    auto fn = db.prepare("SELECT rva, name, src FROM func");
    while (fn.step()) {
        const auto rva = static_cast<std::uint32_t>(fn.columnInt(0));
        a.functions_[rva] = Function{rva, fn.columnText(1), parseSource(fn.columnText(2))};
    }
    auto rg = db.prepare("SELECT start_rva, end_rva, kind, src FROM range");
    while (rg.step())
        a.addRange(static_cast<std::uint32_t>(rg.columnInt(0)), static_cast<std::uint32_t>(rg.columnInt(1)),
                   parseKind(rg.columnText(2)), parseSource(rg.columnText(3)));
    auto lb = db.prepare("SELECT rva, text FROM label");
    while (lb.step()) a.labels_[static_cast<std::uint32_t>(lb.columnInt(0))] = lb.columnText(1);
    auto nt = db.prepare("SELECT rva, text FROM note");
    while (nt.step()) a.notes_[static_cast<std::uint32_t>(nt.columnInt(0))] = nt.columnText(1);

    return a;
}
