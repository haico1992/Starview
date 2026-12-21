// ============================================================================
// sv_mime.cpp — default image viewer associations via mimeapps.list
// ----------------------------------------------------------------------------
// Implements the freedesktop Default Applications spec: rewrites
// $XDG_CONFIG_HOME/mimeapps.list so every supported image MIME type maps to
// starview.desktop. Preserves all unrelated sections/entries, comments and
// other applications' defaults. Pure filesystem work on purpose: the same
// code is exercised headlessly in sv-shims-test.
// ============================================================================
#include "sv_mime.h"
#include "sv_ini.h"

#include <algorithm>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <map>
#include <set>
#include <sstream>
#include <string>
#include <vector>

namespace svmime {

namespace fs = std::filesystem;

namespace {

const char* const kDesktopFile = "starview.desktop";

std::string Env(const char* name) {
    const char* v = std::getenv(name);
    return v ? std::string(v) : std::string();
}

std::string HomeDir() {
    std::string h = Env("HOME");
    return h.empty() ? std::string(".") : h;
}

std::string XdgDataHome() {
    std::string v = Env("XDG_DATA_HOME");
    if (!v.empty() && v[0] == '/') return v;
    return HomeDir() + "/.local/share";
}

std::string XdgConfigHome() {
    std::string v = Env("XDG_CONFIG_HOME");
    if (!v.empty() && v[0] == '/') return v;
    return HomeDir() + "/.config";
}

std::string Trim(const std::string& s) {
    size_t a = s.find_first_not_of(" \t\r\n");
    if (a == std::string::npos) return "";
    size_t b = s.find_last_not_of(" \t\r\n");
    return s.substr(a, b - a + 1);
}

std::string Lower(std::string s) {
    for (char& c : s) {
        if (c >= 'A' && c <= 'Z') c = static_cast<char>(c - 'A' + 'a');
    }
    return s;
}

// The installed desktop id, or empty when Starview is not installed as a
// package (.desktop missing). Set via env/hook for tests.
std::string g_desktopIdOverride;

// Desktop file lookup per the freedesktop spec: $XDG_DATA_HOME/applications
// then each $XDG_DATA_DIRS entry (default /usr/local/share:/usr/share).
std::vector<std::string> XdgDataDirs() {
    std::vector<std::string> out;
    const char* dirs = std::getenv("XDG_DATA_DIRS");
    std::string s = (dirs && *dirs) ? std::string(dirs)
                                    : std::string("/usr/local/share:/usr/share");
    std::string cur;
    for (char ch : s) {
        if (ch == ':') {
            if (!cur.empty()) out.push_back(cur);
            cur.clear();
        } else cur += ch;
    }
    if (!cur.empty()) out.push_back(cur);
    return out;
}

std::string ResolveDesktopId() {
    if (!g_desktopIdOverride.empty()) return g_desktopIdOverride;
    std::vector<std::string> candidates;
    candidates.push_back(XdgDataHome() + "/applications/" + std::string(kDesktopFile));
    for (const auto& d : XdgDataDirs())
        candidates.push_back(d + "/applications/" + kDesktopFile);
    for (const auto& p : candidates) {
        std::error_code ec;
        if (fs::exists(p, ec)) return kDesktopFile;
    }
    return "";
}

std::string MimeAppsListPath() {
    return XdgConfigHome() + "/mimeapps.list";
}

// Drop duplicate handlers from an "app1.desktop;app2.desktop" value, keeping
// the first occurrence of each, then append `desktopId` at the front if it
// is not already there.
std::string AddDefaultHandler(const std::string& value, const std::string& desktopId) {
    std::vector<std::string> items;
    std::set<std::string> seen;
    std::string cur;
    for (char ch : value) {
        if (ch == ';') {
            std::string t = Trim(cur);
            if (!t.empty() && seen.insert(t).second) items.push_back(t);
            cur.clear();
        } else {
            cur += ch;
        }
    }
    {
        std::string t = Trim(cur);
        if (!t.empty() && seen.insert(t).second) items.push_back(t);
    }
    std::vector<std::string> out;
    out.push_back(desktopId);
    for (const auto& it : items) {
        if (it == desktopId) continue;
        out.push_back(it);
    }
    std::string joined;
    for (const auto& it : out) {
        joined += it;
        joined += ';';
    }
    return joined;
}

} // namespace

void SetDesktopIdOverride(const std::string& id) { g_desktopIdOverride = id; }

const std::vector<std::string>& SupportedMimeTypes() {
    // Mirrors packaging/starview.desktop MimeType=. Keep both lists in sync.
    static const std::vector<std::string> kMimes = {
        // Core formats
        "image/jpeg", "image/png", "image/apng", "image/bmp", "image/gif",
        "image/webp", "image/avif", "image/jxl", "image/tiff", "image/heif",
        "image/heic", "image/x-icon", "image/vnd.microsoft.icon", "image/qoi",
        "image/x-tga", "image/x-portable-pixmap", "image/x-portable-graymap",
        "image/x-portable-bitmap", "image/x-portable-anymap",
        "image/vnd.wap.wbmp",
        // Camera RAW (freedesktop shared-mime-info types)
        "image/x-dcraw", "image/x-adobe-dng", "image/x-canon-cr2",
        "image/x-canon-cr3", "image/x-canon-crw", "image/x-fuji-raf",
        "image/x-nikon-nef", "image/x-nikon-nrw", "image/x-olympus-orf",
        "image/x-panasonic-rw2", "image/x-pentax-pef", "image/x-sony-arw",
        "image/x-sony-srf", "image/x-sony-sr2", "image/x-kodak-dcr",
        "image/x-kodak-kdc", "image/x-minolta-mrw", "image/x-samsung-srw",
        "image/x-sigma-x3f",
    };
    return kMimes;
}

bool AssociationsApplied() {
    return svini::GetInt(L"FirstRun", L"AssociationsOffered", 0) != 0;
}

void MarkAssociationsApplied() {
    svini::Write(L"FirstRun", L"AssociationsOffered", L"1");
}

bool DesktopFileInstalled() { return !ResolveDesktopId().empty(); }

int SetAsDefaultViewer(std::string* error) {
    const std::string desktopId = ResolveDesktopId();
    if (desktopId.empty()) {
        if (error) *error = "Starview is not installed as a package (no starview.desktop found)";
        return -1;
    }

    const std::string path = MimeAppsListPath();
    std::vector<std::string> lines;
    {
        std::ifstream in(path);
        std::string l;
        while (std::getline(in, l)) {
            if (!l.empty() && l.back() == '\r') l.pop_back();
            lines.push_back(l);
        }
    }

    const std::string kDefaultHeader = "[Default Applications]";
    const std::string kAddedHeader = "[Added Associations]";
    const auto& mimes = SupportedMimeTypes();

    auto findSection = [&](const std::string& header, size_t from = 0) -> size_t {
        for (size_t i = from; i < lines.size(); ++i) {
            if (Trim(lines[i]) == header) return i;
        }
        return std::string::npos;
    };

    // ---- [Default Applications] ---------------------------------------
    size_t defStart = findSection(kDefaultHeader);
    if (defStart == std::string::npos) {
        // Append a fresh section at the end (with a separating blank line).
        if (!lines.empty() && !Trim(lines.back()).empty()) lines.push_back("");
        defStart = lines.size();
        lines.push_back(kDefaultHeader);
    }
    // Section range: up to the next [section] header.
    size_t defEnd = lines.size();
    for (size_t i = defStart + 1; i < lines.size(); ++i) {
        const std::string t = Trim(lines[i]);
        if (!t.empty() && t.front() == '[' && t.back() == ']') {
            defEnd = i;
            break;
        }
    }
    std::set<std::string> wanted(mimes.begin(), mimes.end());
    std::map<std::string, std::string> existing;
    for (size_t i = defStart + 1; i < defEnd; ++i) {
        const std::string t = Trim(lines[i]);
        if (t.empty() || t[0] == '#' || t[0] == ';') continue;
        const size_t eq = t.find('=');
        if (eq == std::string::npos) continue;
        const std::string key = Lower(Trim(t.substr(0, eq)));
        existing[key] = Trim(t.substr(eq + 1));
    }
    // Update existing keys in place, then append missing ones at the end of
    // the section (before its trailing blank lines).
    for (size_t i = defStart + 1; i < defEnd; ++i) {
        const std::string t = Trim(lines[i]);
        if (t.empty() || t[0] == '#' || t[0] == ';') continue;
        const size_t eq = t.find('=');
        if (eq == std::string::npos) continue;
        const std::string key = Lower(Trim(t.substr(0, eq)));
        if (!wanted.count(key)) continue;
        lines[i] = Trim(t.substr(0, eq)) + "=" + AddDefaultHandler(Trim(t.substr(eq + 1)), desktopId);
    }
    std::vector<std::string> additions;
    for (const auto& m : mimes) {
        if (existing.count(m)) continue;
        additions.push_back(m + "=" + desktopId);
    }
    // Insert after the last non-blank line of the section.
    size_t ins = defStart + 1;
    for (size_t i = defStart + 1; i < defEnd; ++i) {
        if (!Trim(lines[i]).empty()) ins = i + 1;
    }
    if (!additions.empty()) {
        lines.insert(lines.begin() + static_cast<long>(ins), additions.begin(), additions.end());
    }

    // ---- [Added Associations] ------------------------------------------
    {
        size_t addStart = findSection(kAddedHeader);
        if (addStart == std::string::npos) {
            // Only needed if an existing [Default Applications] entry was
            // replaced by a foreign key; the spec recommends listing the
            // handler here too. Append the section when missing.
            if (!lines.empty() && !Trim(lines.back()).empty()) lines.push_back("");
            addStart = lines.size();
            lines.push_back(kAddedHeader);
            for (const auto& m : mimes) lines.push_back(m + "=" + desktopId + ";");
        } else {
            size_t addEnd = lines.size();
            for (size_t i = addStart + 1; i < lines.size(); ++i) {
                const std::string t = Trim(lines[i]);
                if (!t.empty() && t.front() == '[' && t.back() == ']') { addEnd = i; break; }
            }
            std::map<std::string, size_t> keyLine;
            for (size_t i = addStart + 1; i < addEnd; ++i) {
                const std::string t = Trim(lines[i]);
                const size_t eq = t.find('=');
                if (eq != std::string::npos)
                    keyLine[Lower(Trim(t.substr(0, eq)))] = i;
            }
            std::vector<std::string> addAdditions;
            for (const auto& m : mimes) {
                auto it = keyLine.find(m);
                if (it != keyLine.end()) {
                    const std::string& line = lines[it->second];
                    const size_t eq = line.find('=');
                    const std::string val = Trim(line.substr(eq + 1));
                    std::vector<std::string> items;
                    std::string cur;
                    for (char ch : val) {
                        if (ch == ';') {
                            std::string t = Trim(cur);
                            if (!t.empty()) items.push_back(t);
                            cur.clear();
                        } else cur += ch;
                    }
                    {
                        std::string t = Trim(cur);
                        if (!t.empty()) items.push_back(t);
                    }
                    if (std::find(items.begin(), items.end(), desktopId) == items.end())
                        items.insert(items.begin(), desktopId);
                    std::string joined;
                    for (const auto& x : items) { joined += x; joined += ';'; }
                    lines[it->second] = m + "=" + joined;
                } else {
                    addAdditions.push_back(m + "=" + desktopId + ";");
                }
            }
            if (!addAdditions.empty()) {
                size_t insA = addStart + 1;
                for (size_t i = addStart + 1; i < addEnd; ++i) {
                    if (!Trim(lines[i]).empty()) insA = i + 1;
                }
                lines.insert(lines.begin() + static_cast<long>(insA),
                             addAdditions.begin(), addAdditions.end());
            }
        }
    }

    // Write atomically.
    std::error_code ec;
    fs::create_directories(XdgConfigHome(), ec);
    std::string out;
    for (const auto& l : lines) { out += l; out += '\n'; }
    const std::string tmp = path + ".tmp";
    {
        std::ofstream f(tmp, std::ios::binary | std::ios::trunc);
        if (!f) {
            if (error) *error = "cannot write " + path;
            return -1;
        }
        f << out;
        if (!f.good()) {
            if (error) *error = "write failed for " + path;
            return -1;
        }
    }
    fs::rename(tmp, path, ec);
    if (ec) {
        if (error) *error = "cannot replace " + path;
        return -1;
    }

    MarkAssociationsApplied();
    return static_cast<int>(mimes.size());
}

} // namespace svmime
