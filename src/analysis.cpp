#include "analysis.h"

#include "pe_info.h"

#include <cstdio>
#include <fstream>
#include <iterator>
#include <sstream>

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

std::string hex(std::uint64_t v, int width = 0) {
    char buf[32];
    std::snprintf(buf, sizeof buf, "0x%0*llx", width, static_cast<unsigned long long>(v));
    return buf;
}

std::string quote(const std::string& s) {
    std::string out = "\"";
    for (char c : s) {
        switch (c) {
            case '"': out += "\\\""; break;
            case '\\': out += "\\\\"; break;
            case '\n': out += "\\n"; break;
            case '\r': out += "\\r"; break;
            default: out += c;
        }
    }
    return out + '"';
}

// Splits a line into whitespace-separated tokens; "quoted text" (with \ escapes) is one token.
// A token like name="a b" keeps its prefix, and the quotes are removed.
std::vector<std::string> tokenize(const std::string& line) {
    std::vector<std::string> tokens;
    std::string cur;
    bool inQuote = false, any = false;
    for (std::size_t i = 0; i < line.size(); ++i) {
        char c = line[i];
        if (inQuote) {
            if (c == '\\' && i + 1 < line.size()) {
                char n = line[++i];
                cur += n == 'n' ? '\n' : n == 'r' ? '\r' : n;
            } else if (c == '"') {
                inQuote = false;
            } else {
                cur += c;
            }
        } else if (c == '"') {
            inQuote = true;
            any = true;
        } else if (c == ' ' || c == '\t' || c == '\r') {
            if (any || !cur.empty()) tokens.push_back(cur);
            cur.clear();
            any = false;
        } else {
            cur += c;
        }
    }
    if (any || !cur.empty()) tokens.push_back(cur);
    return tokens;
}

std::optional<std::uint64_t> parseNumber(const std::string& s) {
    if (s.empty()) return std::nullopt;
    try {
        std::size_t used = 0;
        auto v = std::stoull(s, &used, 0);
        if (used != s.size()) return std::nullopt;
        return v;
    } catch (...) {
        return std::nullopt;
    }
}

// Value of a "key=value" token, or nullopt if the token has another key.
std::optional<std::string> keyValue(const std::string& token, const std::string& key) {
    if (token.size() > key.size() && token.compare(0, key.size(), key) == 0 && token[key.size()] == '=')
        return token.substr(key.size() + 1);
    return std::nullopt;
}

Source parseSource(const std::string& s) {
    for (auto& e : kSources) if (s == e.name) return e.s;
    return Source::User;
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

// ---- text format ----

std::string Analysis::serialize() const {
    std::ostringstream out;
    out << "punger-analysis 1\n";
    if (bound_) {
        char h[32];
        std::snprintf(h, sizeof h, "%016llx", static_cast<unsigned long long>(binaryHash_));
        out << "binary size=" << binarySize_ << " hash=" << h << "\n";
    }
    if (imageBase) out << "image_base " << hex(imageBase) << "\n";
    for (auto& [rva, f] : functions_) {
        out << "func " << hex(rva) << " src=" << toString(f.source);
        if (!f.name.empty()) out << " name=" << quote(f.name);
        out << "\n";
    }
    for (auto& [start, r] : ranges_)
        out << "range " << hex(start) << ' ' << hex(r.end) << ' ' << toString(r.kind)
            << " src=" << toString(r.source) << "\n";
    for (auto& [rva, t] : labels_) out << "label " << hex(rva) << ' ' << quote(t) << "\n";
    for (auto& [rva, t] : notes_) out << "note " << hex(rva) << ' ' << quote(t) << "\n";
    return out.str();
}

Analysis Analysis::parse(const std::string& text) {
    Analysis a;
    std::istringstream in(text);
    std::string line;
    while (std::getline(in, line)) {
        auto t = tokenize(line);
        if (t.empty() || t[0][0] == '#') continue;
        const std::string& cmd = t[0];

        if (cmd == "binary") {
            for (std::size_t i = 1; i < t.size(); ++i) {
                if (auto v = keyValue(t[i], "size")) { if (auto n = parseNumber(*v)) a.binarySize_ = *n; }
                else if (auto h = keyValue(t[i], "hash")) {
                    if (auto n = parseNumber("0x" + *h)) { a.binaryHash_ = *n; a.bound_ = true; }
                }
            }
        } else if (cmd == "image_base" && t.size() >= 2) {
            if (auto n = parseNumber(t[1])) a.imageBase = *n;
        } else if (cmd == "func" && t.size() >= 2) {
            auto rva = parseNumber(t[1]);
            if (!rva) continue;
            Source src = Source::User;
            std::string name;
            for (std::size_t i = 2; i < t.size(); ++i) {
                if (auto v = keyValue(t[i], "src")) src = parseSource(*v);
                else if (auto n = keyValue(t[i], "name")) name = *n;
            }
            a.functions_[static_cast<std::uint32_t>(*rva)] = Function{static_cast<std::uint32_t>(*rva), name, src};
        } else if (cmd == "range" && t.size() >= 4) {
            auto s = parseNumber(t[1]);
            auto e = parseNumber(t[2]);
            if (!s || !e) continue;
            RangeKind kind = RangeKind::Code;
            for (auto& k : kKinds) if (t[3] == k.name) kind = k.k;
            Source src = Source::User;
            for (std::size_t i = 4; i < t.size(); ++i)
                if (auto v = keyValue(t[i], "src")) src = parseSource(*v);
            a.addRange(static_cast<std::uint32_t>(*s), static_cast<std::uint32_t>(*e), kind, src);
        } else if ((cmd == "label" || cmd == "note") && t.size() >= 3) {
            auto rva = parseNumber(t[1]);
            if (!rva) continue;
            (cmd == "label" ? a.labels_ : a.notes_)[static_cast<std::uint32_t>(*rva)] = t[2];
        }
        // anything else: written by a newer version, ignored
    }
    return a;
}

bool Analysis::save(const std::filesystem::path& path) const {
    std::ofstream out(path, std::ios::binary | std::ios::trunc);
    if (!out) return false;
    out << serialize();
    return static_cast<bool>(out);
}

std::optional<Analysis> Analysis::load(const std::filesystem::path& path, std::string& error) {
    std::ifstream in(path, std::ios::binary);
    if (!in) { error = "cannot open " + path.string(); return std::nullopt; }
    std::string text((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
    if (text.rfind("punger-analysis ", 0) != 0) { error = "not a punger analysis file"; return std::nullopt; }
    return parse(text);
}
