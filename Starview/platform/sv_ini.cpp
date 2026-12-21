// ============================================================================
// sv_ini.cpp — XDG paths + Win32-semantics INI reader/writer
// ============================================================================
#include "sv_ini.h"

#include <cctype>
#include <cerrno>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <map>
#include <sstream>
#include <sys/stat.h>
#include <unistd.h>
#include <vector>

namespace svini {

namespace {

std::string Env(const char* name) {
    const char* v = getenv(name);
    return v ? std::string(v) : std::string();
}

std::string HomeDir() {
    std::string h = Env("HOME");
    return h.empty() ? std::string(".") : h;
}

std::string XdgBase(const char* envVar, const char* fallbackRel) {
    std::string v = Env(envVar);
    if (!v.empty() && v[0] == '/') return v;
    return HomeDir() + fallbackRel;
}

// ASCII lowercase (INI keys are ASCII in practice; UTF-8 bytes pass through).
std::string Lower(const std::string& s) {
    std::string out = s;
    for (char& c : out)
        c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    return out;
}

std::string Trim(const std::string& s) {
    size_t b = s.find_first_not_of(" \t\r\n");
    if (b == std::string::npos) return "";
    size_t e = s.find_last_not_of(" \t\r\n");
    return s.substr(b, e - b + 1);
}

std::string W2U8(const std::wstring& w) {
    std::string out;
    out.reserve(w.size());
    for (size_t i = 0; i < w.size(); ++i) {
        uint32_t c = static_cast<uint32_t>(w[i]);
        if (c >= 0xD800 && c <= 0xDBFF && i + 1 < w.size()) {
            uint32_t lo = static_cast<uint32_t>(w[i + 1]);
            if (lo >= 0xDC00 && lo <= 0xDFFF) {
                c = 0x10000 + ((c - 0xD800) << 10) + (lo - 0xDC00);
                ++i;
            }
        }
        if (c < 0x80) {
            out += static_cast<char>(c);
        } else if (c < 0x800) {
            out += static_cast<char>(0xC0 | (c >> 6));
            out += static_cast<char>(0x80 | (c & 0x3F));
        } else if (c < 0x10000) {
            out += static_cast<char>(0xE0 | (c >> 12));
            out += static_cast<char>(0x80 | ((c >> 6) & 0x3F));
            out += static_cast<char>(0x80 | (c & 0x3F));
        } else {
            out += static_cast<char>(0xF0 | (c >> 18));
            out += static_cast<char>(0x80 | ((c >> 12) & 0x3F));
            out += static_cast<char>(0x80 | ((c >> 6) & 0x3F));
            out += static_cast<char>(0x80 | (c & 0x3F));
        }
    }
    return out;
}

std::wstring U82W(const std::string& s) {
    std::wstring out;
    out.reserve(s.size());
    for (size_t i = 0; i < s.size();) {
        unsigned char c = static_cast<unsigned char>(s[i]);
        uint32_t cp;
        size_t n;
        if (c < 0x80) { cp = c; n = 1; }
        else if ((c & 0xE0) == 0xC0 && i + 1 < s.size()) { cp = c & 0x1F; n = 2; }
        else if ((c & 0xF0) == 0xE0 && i + 2 < s.size()) { cp = c & 0x0F; n = 3; }
        else if ((c & 0xF8) == 0xF0 && i + 3 < s.size()) { cp = c & 0x07; n = 4; }
        else { cp = 0xFFFD; n = 1; }
        for (size_t k = 1; k < n; ++k) {
            unsigned char cc = static_cast<unsigned char>(s[i + k]);
            if ((cc & 0xC0) != 0x80) { cp = 0xFFFD; n = 1; break; }
            cp = (cp << 6) | (cc & 0x3F);
        }
        out += static_cast<wchar_t>(cp);
        i += n;
    }
    return out;
}

std::string ResolveFile(const std::wstring& filePath) {
    if (filePath.empty()) return IniPath();
    std::string rel = W2U8(filePath);
    if (!rel.empty() && rel[0] == '/') return rel;
    return ConfigDir() + "/" + rel;
}

// Parse one line into (kind, section/key, value) entries.
struct IniLine {
    enum Kind { Blank, Comment, Section, KeyValue, Other } kind = Other;
    std::string section; // for Section: name; for KeyValue: owning section
    std::string key;
    std::string value;
    std::string raw;
};

std::vector<IniLine> ParseIni(const std::string& text) {
    std::vector<IniLine> lines;
    std::string curSection;
    std::istringstream in(text);
    std::string raw;
    while (std::getline(in, raw)) {
        if (!raw.empty() && raw.back() == '\r') raw.pop_back();
        IniLine l;
        l.raw = raw;
        std::string t = Trim(raw);
        if (t.empty()) {
            l.kind = IniLine::Blank;
        } else if (t[0] == ';' || t[0] == '#') {
            l.kind = IniLine::Comment;
        } else if (t.front() == '[' && t.back() == ']') {
            curSection = Trim(t.substr(1, t.size() - 2));
            l.kind = IniLine::Section;
            l.section = curSection;
        } else {
            size_t eq = t.find('=');
            if (eq != std::string::npos) {
                l.kind = IniLine::KeyValue;
                l.section = curSection;
                l.key = Trim(t.substr(0, eq));
                l.value = Trim(t.substr(eq + 1));
                // Win32 strips surrounding quotes from values.
                if (l.value.size() >= 2 && l.value.front() == '"' &&
                    l.value.back() == '"') {
                    l.value = l.value.substr(1, l.value.size() - 2);
                }
            }
        }
        lines.push_back(std::move(l));
    }
    return lines;
}

std::string ReadFile(const std::string& path) {
    std::ifstream f(path, std::ios::binary);
    if (!f) return {};
    std::ostringstream ss;
    ss << f.rdbuf();
    return ss.str();
}

bool WriteFileAtomic(const std::string& path, const std::string& content) {
    std::string tmp = path + ".tmp";
    {
        std::ofstream f(tmp, std::ios::binary | std::ios::trunc);
        if (!f) return false;
        f.write(content.data(), static_cast<std::streamsize>(content.size()));
        if (!f) return false;
    }
    std::error_code ec;
    std::filesystem::rename(tmp, path, ec);
    if (ec) {
        std::filesystem::remove(tmp, ec);
        return false;
    }
    return true;
}

} // namespace

std::string ConfigDir() { return XdgBase("XDG_CONFIG_HOME", "/.config") + "/Starview"; }
std::string DataDir() { return XdgBase("XDG_DATA_HOME", "/.local/share") + "/Starview"; }
std::string CacheDir() { return XdgBase("XDG_CACHE_HOME", "/.cache") + "/Starview"; }
std::string RuntimeDir() {
    std::string r = Env("XDG_RUNTIME_DIR");
    if (!r.empty()) return r;
    return "/tmp/starview-" + std::to_string(static_cast<long>(getuid()));
}
std::string IniPath() { return ConfigDir() + "/Starview.ini"; }

bool EnsureDir(const std::string& dir) {
    std::error_code ec;
    std::filesystem::create_directories(dir, ec);
    return std::filesystem::is_directory(dir, ec);
}

unsigned int GetString(const std::wstring& section, const std::wstring& key,
                       const std::wstring& def, std::wstring& out,
                       const std::wstring& filePath) {
    const std::string sec = Lower(W2U8(section));
    const std::string k = Lower(W2U8(key));
    const std::string text = ReadFile(ResolveFile(filePath));
    if (text.empty()) {
        out = def;
        return static_cast<unsigned int>(def.size());
    }
    std::string found;
    bool have = false;
    for (const auto& l : ParseIni(text)) {
        if (l.kind == IniLine::KeyValue && Lower(l.section) == sec &&
            Lower(l.key) == k) {
            found = l.value; // last occurrence wins, like Win32
            have = true;
        }
    }
    out = have ? U82W(found) : def;
    return static_cast<unsigned int>(out.size());
}

unsigned int GetInt(const std::wstring& section, const std::wstring& key,
                    int def, const std::wstring& filePath) {
    std::wstring s;
    GetString(section, key, L"", s, filePath);
    if (s.empty()) return static_cast<unsigned int>(def);
    try {
        return static_cast<unsigned int>(std::stoi(s));
    } catch (...) {
        return static_cast<unsigned int>(def);
    }
}

bool Write(const std::wstring& section, const std::wstring& key,
           const std::wstring& value, const std::wstring& filePath) {
    const std::string path = ResolveFile(filePath);
    if (!EnsureDir(std::filesystem::path(path).parent_path().string()))
        return false;

    const std::string sec = W2U8(section);
    const std::string k = W2U8(key);
    const std::string v = W2U8(value);
    const std::string secLower = Lower(sec);
    const std::string kLower = Lower(k);

    const std::string text = ReadFile(path);
    std::vector<std::string> lines;
    {
        std::istringstream in(text);
        std::string l;
        while (std::getline(in, l)) {
            if (!l.empty() && l.back() == '\r') l.pop_back();
            lines.push_back(l);
        }
    }

    std::string curSection;
    size_t sectionStart = SIZE_MAX;  // line index of [section]
    size_t sectionEnd = SIZE_MAX;    // first line after section content
    size_t keyLine = SIZE_MAX;
    for (size_t i = 0; i < lines.size(); ++i) {
        std::string t = Trim(lines[i]);
        if (!t.empty() && t.front() == '[' && t.back() == ']') {
            curSection = Lower(Trim(t.substr(1, t.size() - 2)));
            if (curSection == secLower) {
                sectionStart = i;
                sectionEnd = lines.size();
            } else if (sectionStart != SIZE_MAX && sectionEnd == lines.size()) {
                sectionEnd = i; // next section begins: current one ended
            }
            continue;
        }
        if (Lower(curSection) == secLower && sectionStart != SIZE_MAX) {
            size_t eq = t.find('=');
            if (eq != std::string::npos && Lower(Trim(t.substr(0, eq))) == kLower) {
                keyLine = i;
            }
        }
    }

    if (keyLine != SIZE_MAX) {
        lines[keyLine] = k + "=" + v;
    } else if (sectionStart != SIZE_MAX) {
        // Insert after the last non-blank line of the section.
        size_t ins = sectionStart + 1;
        for (size_t i = sectionStart + 1; i < sectionEnd; ++i) {
            if (!Trim(lines[i]).empty()) ins = i + 1;
        }
        lines.insert(lines.begin() + static_cast<long>(ins), k + "=" + v);
    } else {
        if (!lines.empty() && !Trim(lines.back()).empty()) lines.push_back("");
        lines.push_back("[" + sec + "]");
        lines.push_back(k + "=" + v);
    }

    std::string outText;
    for (size_t i = 0; i < lines.size(); ++i) {
        outText += lines[i];
        outText += '\n';
    }
    return WriteFileAtomic(path, outText);
}

bool DeleteKey(const std::wstring& section, const std::wstring& key,
               const std::wstring& filePath) {
    const std::string path = ResolveFile(filePath);
    const std::string text = ReadFile(path);
    if (text.empty()) return false;
    const std::string secLower = Lower(W2U8(section));
    const std::string kLower = Lower(W2U8(key));

    std::vector<std::string> lines;
    {
        std::istringstream in(text);
        std::string l;
        while (std::getline(in, l)) {
            if (!l.empty() && l.back() == '\r') l.pop_back();
            lines.push_back(l);
        }
    }
    std::string curSection;
    bool removed = false;
    for (size_t i = 0; i < lines.size();) {
        std::string t = Trim(lines[i]);
        if (!t.empty() && t.front() == '[' && t.back() == ']') {
            curSection = Lower(Trim(t.substr(1, t.size() - 2)));
            ++i;
            continue;
        }
        if (Lower(curSection) == secLower) {
            size_t eq = t.find('=');
            if (eq != std::string::npos && Lower(Trim(t.substr(0, eq))) == kLower) {
                lines.erase(lines.begin() + static_cast<long>(i));
                removed = true;
                continue;
            }
        }
        ++i;
    }
    if (!removed) return false;
    std::string outText;
    for (const auto& l : lines) { outText += l; outText += '\n'; }
    return WriteFileAtomic(path, outText);
}

} // namespace svini
