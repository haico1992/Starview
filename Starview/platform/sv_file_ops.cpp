// ============================================================================
// sv_file_ops.cpp — trash / reveal / natural sort
// ============================================================================
#include "sv_file_ops.h"
#include "sv_ini.h"

#include <algorithm>
#include <cerrno>
#include <cstdio>
#include <cwctype>
#include <cstdlib>
#include <cstring>
#include <ctime>
#include <filesystem>
#include <spawn.h>
#include <sys/wait.h>
#include <unistd.h>
#include <vector>

extern char** environ;

namespace svfileops {

namespace fs = std::filesystem;

namespace {

std::string W2U8(const std::wstring& w) {
    std::string out;
    for (size_t i = 0; i < w.size(); ++i) {
        uint32_t c = static_cast<uint32_t>(w[i]);
        if (c >= 0xD800 && c <= 0xDBFF && i + 1 < w.size()) {
            uint32_t lo = static_cast<uint32_t>(w[i + 1]);
            if (lo >= 0xDC00 && lo <= 0xDFFF) {
                c = 0x10000 + ((c - 0xD800) << 10) + (lo - 0xDC00);
                ++i;
            }
        }
        if (c < 0x80) out += static_cast<char>(c);
        else if (c < 0x800) {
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
    for (size_t i = 0; i < s.size();) {
        unsigned char c = static_cast<unsigned char>(s[i]);
        uint32_t cp;
        size_t n;
        if (c < 0x80) { cp = c; n = 1; }
        else if ((c & 0xE0) == 0xC0) { cp = c & 0x1F; n = 2; }
        else if ((c & 0xF0) == 0xE0) { cp = c & 0x0F; n = 3; }
        else { cp = c & 0x07; n = 4; }
        for (size_t k = 1; k < n && i + k < s.size(); ++k)
            cp = (cp << 6) | (static_cast<unsigned char>(s[i + k]) & 0x3F);
        out += static_cast<wchar_t>(cp);
        i += n;
    }
    return out;
}

// Percent-encode per the freedesktop trash spec (RFC 2396 unsafe set).
std::string PercentEncode(const std::string& s) {
    static const char* hex = "0123456789ABCDEF";
    std::string out;
    for (unsigned char c : s) {
        if ((c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') ||
            (c >= '0' && c <= '9') || c == '/' || c == '-' || c == '_' ||
            c == '.' || c == '~') {
            out += static_cast<char>(c);
        } else {
            out += '%';
            out += hex[c >> 4];
            out += hex[c & 0xF];
        }
    }
    return out;
}

std::string IsoTimeNow() {
    char buf[32];
    std::time_t now = std::time(nullptr);
    std::tm tm{};
    localtime_r(&now, &tm);
    std::strftime(buf, sizeof(buf), "%Y-%m-%dT%H:%M:%S", &tm);
    return buf;
}

bool CopyRecursive(const fs::path& from, const fs::path& to, std::error_code& ec) {
    if (fs::is_directory(from, ec)) {
        fs::create_directories(to, ec);
        if (ec) return false;
        for (const auto& entry : fs::directory_iterator(from, ec)) {
            if (ec) return false;
            if (!CopyRecursive(entry.path(), to / entry.path().filename(), ec))
                return false;
        }
        return true;
    }
    fs::copy_file(from, to, fs::copy_options::overwrite_existing, ec);
    return !ec;
}

bool TrashOnSameFilesystem(const fs::path& target, const fs::path& trashDir,
                           const std::string& canonical, std::wstring* error) {
    std::error_code ec;
    const fs::path files = trashDir / "files";
    const fs::path info = trashDir / "info";
    fs::create_directories(files, ec);
    fs::create_directories(info, ec);
    if (ec) {
        if (error) *error = U82W("cannot create trash directories: " + ec.message());
        return false;
    }

    const std::string base = target.filename().string();
    std::string name = base;
    for (int i = 1; fs::exists(files / name, ec) || fs::exists(info / (name + ".trashinfo"), ec); ++i) {
        name = base + "." + std::to_string(i);
    }

    const fs::path infoPath = info / (name + ".trashinfo");
    {
        std::FILE* f = std::fopen(infoPath.c_str(), "wb");
        if (!f) {
            if (error) *error = U82W("cannot write trashinfo: " + std::string(std::strerror(errno)));
            return false;
        }
        std::string content = "[Trash Info]\nPath=" + PercentEncode(canonical) +
                              "\nDeletionDate=" + IsoTimeNow() + "\n";
        std::fwrite(content.data(), 1, content.size(), f);
        std::fclose(f);
    }

    fs::rename(target, files / name, ec);
    if (ec) {
        // Cross-device: copy then remove.
        std::error_code cec;
        if (CopyRecursive(target, files / name, cec)) {
            fs::remove_all(target, cec);
            if (!cec) return true;
        }
        fs::remove(infoPath, cec);
        if (error) *error = U82W("cannot move to trash: " + ec.message());
        return false;
    }
    return true;
}

} // namespace

bool MoveToTrash(const std::wstring& path, std::wstring* error) {
    std::error_code ec;
    const fs::path target(W2U8(path));
    if (!fs::exists(target, ec)) {
        if (error) *error = L"file does not exist";
        return false;
    }
    fs::path canonical = fs::weakly_canonical(target, ec);
    if (ec) canonical = fs::absolute(target, ec);
    const std::string canonicalStr = canonical.string();

    // Home trash per the freedesktop spec.
    const fs::path homeTrash(svini::DataDir());
    (void)homeTrash;
    const std::string dataHome = [] {
        const char* v = getenv("XDG_DATA_HOME");
        if (v && v[0] == '/') return std::string(v);
        const char* h = getenv("HOME");
        return std::string(h ? h : ".") + "/.local/share";
    }();
    const fs::path trashDir = fs::path(dataHome) / "Trash";

    return TrashOnSameFilesystem(target, trashDir, canonicalStr, error);
}

bool RevealInFileManager(const std::wstring& path) {
    std::error_code ec;
    fs::path p(W2U8(path));
    fs::path dir = fs::is_directory(p, ec) ? p : p.parent_path();
    if (dir.empty()) dir = fs::current_path(ec);

    const char* argv[] = {"xdg-open", dir.c_str(), nullptr};
    pid_t pid = 0;
    if (posix_spawnp(&pid, "xdg-open", nullptr, nullptr,
                     const_cast<char**>(argv), environ) != 0)
        return false;
    int status = 0;
    waitpid(pid, &status, 0);
    return WIFEXITED(status) && WEXITSTATUS(status) == 0;
}

int NaturalCompare(const std::wstring& a, const std::wstring& b) {
    size_t i = 0, j = 0;
    while (i < a.size() && j < b.size()) {
        const wchar_t ca = a[i], cb = b[j];
        if (std::iswdigit(ca) && std::iswdigit(cb)) {
            size_t i2 = i, j2 = j;
            while (i2 < a.size() && std::iswdigit(a[i2])) ++i2;
            while (j2 < b.size() && std::iswdigit(b[j2])) ++j2;
            std::wstring na = a.substr(i, i2 - i), nb = b.substr(j, j2 - j);
            while (na.size() > 1 && na[0] == L'0') na.erase(0, 1);
            while (nb.size() > 1 && nb[0] == L'0') nb.erase(0, 1);
            if (na.size() != nb.size()) return na.size() < nb.size() ? -1 : 1;
            int cmp = na.compare(nb);
            if (cmp != 0) return cmp < 0 ? -1 : 1;
            i = i2;
            j = j2;
            continue;
        }
        const wchar_t la = std::towlower(ca), lb = std::towlower(cb);
        if (la != lb) return la < lb ? -1 : 1;
        ++i;
        ++j;
    }
    if (i < a.size()) return 1;
    if (j < b.size()) return -1;
    return 0;
}

} // namespace svfileops
