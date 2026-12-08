#include "ini_file.h"

#include <algorithm>
#include <cctype>
#include <charconv>
#include <fstream>
#include <sstream>
#include <system_error>

namespace fs = std::filesystem;

namespace {

bool isSpace(char c) { return c == ' ' || c == '\t' || c == '\r' || c == '\n'; }

std::string trim(const std::string& s) {
    std::size_t b = 0, e = s.size();
    while (b < e && isSpace(s[b])) ++b;
    while (e > b && isSpace(s[e - 1])) --e;
    return s.substr(b, e - b);
}

std::string lower(std::string s) {
    std::transform(s.begin(), s.end(), s.begin(), [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
    return s;
}

// Value text after '='. Handles "quoted" values with escapes and trailing ; comments.
std::string parseValue(const std::string& raw) {
    std::size_t i = 0;
    while (i < raw.size() && isSpace(raw[i])) ++i;

    if (i < raw.size() && raw[i] == '"') {
        std::string out;
        for (++i; i < raw.size() && raw[i] != '"'; ++i) {
            if (raw[i] == '\\' && i + 1 < raw.size()) {
                switch (raw[i + 1]) {
                    case '\\': out += '\\'; ++i; continue;
                    case '"':  out += '"';  ++i; continue;
                    case 'n':  out += '\n'; ++i; continue;
                    case 'r':  out += '\r'; ++i; continue;
                    case 't':  out += '\t'; ++i; continue;
                    default: break;  // unknown escape: keep the backslash as is
                }
            }
            out += raw[i];
        }
        return out;  // anything after the closing quote (a comment) is ignored
    }

    // Unquoted: a ';' that starts the value or follows whitespace begins a comment.
    std::size_t end = raw.size();
    for (std::size_t p = i; p < raw.size(); ++p) {
        if (raw[p] == ';' && (p == i || isSpace(raw[p - 1]))) {
            end = p;
            break;
        }
    }
    return trim(raw.substr(i, end - i));
}

bool needsQuotes(const std::string& v) {
    if (v.empty()) return false;
    if (isSpace(v.front()) || isSpace(v.back())) return true;
    return v.find_first_of(";\"\r\n\t") != std::string::npos;
}

std::string quote(const std::string& v) {
    std::string out = "\"";
    for (char c : v) {
        switch (c) {
            case '\\': out += "\\\\"; break;
            case '"':  out += "\\\""; break;
            case '\n': out += "\\n"; break;
            case '\r': out += "\\r"; break;
            case '\t': out += "\\t"; break;
            default:   out += c;
        }
    }
    return out + '"';
}

}  // namespace

IniFile IniFile::parse(const std::string& text) {
    IniFile ini;
    std::string section;  // current section, "" until the first [header]

    std::istringstream in(text);
    std::string line;
    while (std::getline(in, line)) {
        const std::string t = trim(line);
        if (t.empty() || t[0] == ';' || t[0] == '#') continue;

        if (t[0] == '[') {
            const auto close = t.find(']');
            if (close == std::string::npos) continue;  // malformed header
            section = trim(t.substr(1, close - 1));
            if (!ini.findSection(section)) ini.sections_.push_back({section, {}});
            continue;
        }

        const auto eq = t.find('=');
        if (eq == std::string::npos) continue;  // not key = value
        const std::string key = trim(t.substr(0, eq));
        if (key.empty()) continue;
        ini.set(section, key, parseValue(t.substr(eq + 1)));
    }
    return ini;
}

IniFile IniFile::load(const fs::path& path) {
    std::ifstream file(path, std::ios::binary);
    if (!file) return {};
    std::ostringstream buf;
    buf << file.rdbuf();
    std::string text = buf.str();
    if (text.compare(0, 3, "\xEF\xBB\xBF") == 0) text.erase(0, 3);  // UTF-8 BOM
    return parse(text);
}

std::string IniFile::toString() const {
    std::string out;
    bool first = true;
    for (const Section& s : sections_) {
        if (s.entries.empty()) continue;
        if (!first) out += "\r\n";
        first = false;
        if (!s.name.empty()) out += "[" + s.name + "]\r\n";
        for (const auto& [key, value] : s.entries) {
            out += key + " = " + (needsQuotes(value) ? quote(value) : value) + "\r\n";
        }
    }
    return out;
}

bool IniFile::save(const fs::path& path) const {
    std::error_code ec;
    if (path.has_parent_path()) fs::create_directories(path.parent_path(), ec);

    fs::path tmp = path;
    tmp += ".tmp";
    {
        std::ofstream file(tmp, std::ios::binary | std::ios::trunc);
        if (!file) return false;
        const std::string text = toString();
        file.write(text.data(), static_cast<std::streamsize>(text.size()));
        if (!file) return false;
    }
    fs::rename(tmp, path, ec);  // replaces an existing file
    if (ec) {
        fs::remove(tmp, ec);
        return false;
    }
    return true;
}

IniFile::Section* IniFile::findSection(const std::string& name) {
    for (Section& s : sections_) if (s.name == name) return &s;
    return nullptr;
}

const IniFile::Section* IniFile::findSection(const std::string& name) const {
    for (const Section& s : sections_) if (s.name == name) return &s;
    return nullptr;
}

std::optional<std::string> IniFile::get(const std::string& section, const std::string& key) const {
    if (const Section* s = findSection(section)) {
        for (const auto& [k, v] : s->entries) if (k == key) return v;
    }
    return std::nullopt;
}

std::string IniFile::getString(const std::string& section, const std::string& key, const std::string& fallback) const {
    return get(section, key).value_or(fallback);
}

bool IniFile::getBool(const std::string& section, const std::string& key, bool fallback) const {
    const auto v = get(section, key);
    if (!v) return fallback;
    const std::string s = lower(*v);
    if (s == "on" || s == "true" || s == "yes" || s == "1") return true;
    if (s == "off" || s == "false" || s == "no" || s == "0" || s == "none" || s.empty()) return false;
    return fallback;
}

long long IniFile::getInt(const std::string& section, const std::string& key, long long fallback) const {
    const auto v = get(section, key);
    if (!v) return fallback;
    long long n = 0;
    const char* first = v->data();
    const char* last = first + v->size();
    const auto [ptr, ec] = std::from_chars(first, last, n);
    return (ec == std::errc() && ptr == last) ? n : fallback;
}

void IniFile::set(const std::string& section, const std::string& key, const std::string& value) {
    Section* s = findSection(section);
    if (!s) {
        sections_.push_back({section, {}});
        s = &sections_.back();
    }
    for (auto& [k, v] : s->entries) {
        if (k == key) {
            v = value;
            return;
        }
    }
    s->entries.emplace_back(key, value);
}

void IniFile::setBool(const std::string& section, const std::string& key, bool value) {
    set(section, key, value ? "On" : "Off");
}

void IniFile::setInt(const std::string& section, const std::string& key, long long value) {
    set(section, key, std::to_string(value));
}
