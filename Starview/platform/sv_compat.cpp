// ============================================================================
// sv_compat.cpp — POSIX implementations for the Win32 compat layer.
// ============================================================================
#include "sv_compat.h"
#include "sv_wic.h"

#include <map>
#include <vector>
#include <random>
#include <condition_variable>
#include <malloc.h>

namespace svcompat {

// ---------------------------------------------------------------------------
// UTF conversion (UTF-32 wchar_t <-> UTF-8)
// ---------------------------------------------------------------------------
size_t WideToUtf8Buf(const wchar_t* src, size_t srcChars, char* dst, size_t dstChars) {
    if (!dst || dstChars == 0) return 0;
    size_t out = 0;
    for (size_t i = 0; i < srcChars; ++i) {
        uint32_t c = (uint32_t)src[i];
        if (c == 0) break;
        char enc[4]; size_t n;
        if (c < 0x80) { enc[0] = (char)c; n = 1; }
        else if (c < 0x800) {
            enc[0] = (char)(0xC0 | (c >> 6)); enc[1] = (char)(0x80 | (c & 0x3F)); n = 2;
        } else if (c < 0x10000) {
            enc[0] = (char)(0xE0 | (c >> 12)); enc[1] = (char)(0x80 | ((c >> 6) & 0x3F));
            enc[2] = (char)(0x80 | (c & 0x3F)); n = 3;
        } else if (c <= 0x10FFFF) {
            enc[0] = (char)(0xF0 | (c >> 18)); enc[1] = (char)(0x80 | ((c >> 12) & 0x3F));
            enc[2] = (char)(0x80 | ((c >> 6) & 0x3F)); enc[3] = (char)(0x80 | (c & 0x3F)); n = 4;
        } else {
            enc[0] = '?'; n = 1; // invalid code point
        }
        if (out + n >= dstChars) return 0; // truncation -> error (Win32 semantics)
        std::memcpy(dst + out, enc, n);
        out += n;
    }
    dst[out] = '\0';
    return out;
}

size_t Utf8ToWideBuf(const char* src, size_t srcChars, wchar_t* dst, size_t dstChars) {
    if (!dst || dstChars == 0) return 0;
    size_t out = 0, i = 0;
    while (i < srcChars) {
        unsigned char c = (unsigned char)src[i];
        if (c == 0) break;
        uint32_t cp; size_t n;
        if (c < 0x80) { cp = c; n = 1; }
        else if ((c & 0xE0) == 0xC0 && i + 1 < srcChars) {
            cp = c & 0x1F; n = 2;
        } else if ((c & 0xF0) == 0xE0 && i + 2 < srcChars) {
            cp = c & 0x0F; n = 3;
        } else if ((c & 0xF8) == 0xF0 && i + 3 < srcChars) {
            cp = c & 0x07; n = 4;
        } else { cp = 0xFFFD; n = 1; }
        for (size_t k = 1; k < n; ++k) {
            unsigned char cc = (unsigned char)src[i + k];
            if ((cc & 0xC0) != 0x80) { cp = 0xFFFD; n = 1; break; }
            cp = (cp << 6) | (cc & 0x3F);
        }
        if (out + 1 >= dstChars) return 0;
        dst[out++] = (wchar_t)cp;
        i += n;
    }
    dst[out] = L'\0';
    return out;
}

std::string ToPath(std::wstring_view w) {
    if (w.empty()) return {};
    std::string s(w.size() * 4 + 1, '\0');
    size_t n = WideToUtf8Buf(w.data(), w.size(), s.data(), s.size());
    s.resize(n);
    return s;
}

std::wstring FromPath(std::string_view s) {
    if (s.empty()) return {};
    std::wstring w(s.size() + 1, L'\0');
    size_t n = Utf8ToWideBuf(s.data(), s.size(), w.data(), w.size());
    w.resize(n);
    return w;
}

// ---------------------------------------------------------------------------
// MSVC-style wide printf: %s means wchar_t* on MSVC, char* on glibc.
// Rewrite bare %s -> %ls (leave %ls/%hs alone).
// ---------------------------------------------------------------------------
int MsvcVswprintf(wchar_t* buf, size_t chars, const wchar_t* fmt, va_list ap) {
    std::wstring f;
    for (const wchar_t* p = fmt; *p; ++p) {
        if (*p == L'%') {
            if (p[1] == L'%') { f += L"%%"; ++p; continue; }
            // scan flags/width/precision/length modifiers
            const wchar_t* q = p + 1;
            while (*q && (*q == L'-' || *q == L'+' || *q == L' ' || *q == L'#' || *q == L'0' ||
                          (*q >= L'0' && *q <= L'9') || *q == L'.' || *q == L'*')) ++q;
            if (*q == L'l' || *q == L'h') {
                f.append(p, q + 1); // explicit length: keep as-is
                p = q;
                if (p[1]) f += p[1];
                if (p[1]) ++p;
                continue;
            }
            if (*q == L's') {
                f.append(p, q);
                f += L"ls";
                p = q;
                continue;
            }
            f.append(p, q + 1);
            p = q;
            continue;
        }
        f += *p;
    }
    return std::vswprintf(buf, chars, f.c_str(), ap);
}

// ---------------------------------------------------------------------------
// Time
// ---------------------------------------------------------------------------
uint64_t TimespecToFileTimeTicks(const struct timespec& ts) {
    return kUnixEpochTicks + (uint64_t)ts.tv_sec * 10000000ULL + (uint64_t)ts.tv_nsec / 100ULL;
}
void FileTimeToTimespec(const FILETIME& ft, struct timespec& ts) {
    uint64_t ticks = ((uint64_t)ft.dwHighDateTime << 32) | ft.dwLowDateTime;
    if (ticks < kUnixEpochTicks) { ts.tv_sec = 0; ts.tv_nsec = 0; return; }
    uint64_t rel = ticks - kUnixEpochTicks;
    ts.tv_sec = (time_t)(rel / 10000000ULL);
    ts.tv_nsec = (long)((rel % 10000000ULL) * 100ULL);
}

DWORD ErrnoToWin32(int e) {
    switch (e) {
        case 0: return ERROR_SUCCESS;
        case ENOENT: return ERROR_FILE_NOT_FOUND;
        case EACCES: case EPERM: return ERROR_ACCESS_DENIED;
        case ENOMEM: return ERROR_NOT_ENOUGH_MEMORY;
        case EINVAL: return ERROR_INVALID_PARAMETER;
        case EEXIST: return ERROR_ALREADY_EXISTS;
        case EBADF: return ERROR_INVALID_HANDLE;
        case EIO: return ERROR_READ_FAULT;
        default: return ERROR_INVALID_FUNCTION;
    }
}

// ---------------------------------------------------------------------------
// Message sink
// ---------------------------------------------------------------------------
static PostMessageSink g_sink = nullptr;
void SetPostMessageSink(PostMessageSink sink) { g_sink = sink; }

// ---------------------------------------------------------------------------
// VirtualAlloc emulation: reserve = PROT_NONE mmap, commit = mprotect.
// Tracks reservations so MEM_RELEASE can munmap the whole region.
// ---------------------------------------------------------------------------
struct VaRegion { void* base; size_t size; };
static std::mutex g_vaMutex;
static std::map<void*, VaRegion> g_vaRegions;

void* VirtualAllocImpl(void* addr, size_t size, DWORD type, DWORD protect) {
    (void)protect;
    if (size == 0) { SetLastError(ERROR_INVALID_PARAMETER); return nullptr; }
    long ps = sysconf(_SC_PAGESIZE);
    size = (size + ps - 1) & ~(size_t)(ps - 1);

    if (type & MEM_RESERVE) {
        void* p = mmap(addr, size, PROT_NONE, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
        if (p == MAP_FAILED) { SetLastError(ERROR_NOT_ENOUGH_MEMORY); return nullptr; }
        std::lock_guard lk(g_vaMutex);
        g_vaRegions[p] = {p, size};
        return p;
    }
    if (type & MEM_COMMIT) {
        if (!addr) { SetLastError(ERROR_INVALID_PARAMETER); return nullptr; }
        if (mprotect(addr, size, PROT_READ | PROT_WRITE) != 0) {
            SetLastError(ERROR_NOT_ENOUGH_MEMORY);
            return nullptr;
        }
        return addr;
    }
    SetLastError(ERROR_INVALID_PARAMETER);
    return nullptr;
}

bool VirtualFreeImpl(void* addr, size_t size, DWORD type) {
    if (type & MEM_RELEASE) {
        std::lock_guard lk(g_vaMutex);
        auto it = g_vaRegions.find(addr);
        if (it == g_vaRegions.end()) return false;
        munmap(it->second.base, it->second.size);
        g_vaRegions.erase(it);
        return true;
    }
    if (type & MEM_DECOMMIT) {
        if (!addr || size == 0) return false;
        long ps = sysconf(_SC_PAGESIZE);
        size = (size + ps - 1) & ~(size_t)(ps - 1);
        // Discard physical pages, keep reservation.
        if (mmap(addr, size, PROT_NONE, MAP_PRIVATE | MAP_ANONYMOUS | MAP_FIXED, -1, 0) == MAP_FAILED)
            return false;
        return true;
    }
    return false;
}

// ---------------------------------------------------------------------------
// Temp dir / screen metrics
// ---------------------------------------------------------------------------
const std::wstring& TempDir() {
    static std::wstring dir = []() {
        const char* t = getenv("TMPDIR");
        std::string s = t ? t : "/tmp";
        if (s.empty() || s.back() != '/') s += '/';
        return FromPath(s);
    }();
    return dir;
}

int SystemMetric(int index) {
    switch (index) {
        case SM_CXSCREEN: return 2560;
        case SM_CYSCREEN: return 1600;
        default: return 0;
    }
}

} // namespace svcompat

// ---------------------------------------------------------------------------
// PostMessage bridge (weak default: no-op)
// ---------------------------------------------------------------------------
BOOL sv_post_message(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
    if (svcompat::g_sink) return svcompat::g_sink(hwnd, msg, wp, lp) ? TRUE : FALSE;
    return TRUE;
}

// ---------------------------------------------------------------------------
// File API
// ---------------------------------------------------------------------------
struct SvFile {
    int fd = -1;
    bool deleteOnClose = false;
    std::string path;
};

HANDLE CreateFileW(LPCWSTR path, DWORD access, DWORD share,
                   LPSECURITY_ATTRIBUTES, DWORD creation, DWORD flags, HANDLE) {
    (void)share;
    if (!path) { SetLastError(ERROR_INVALID_PARAMETER); return INVALID_HANDLE_VALUE; }
    std::string p = svcompat::ToPath(path);
    int oflags = 0;
    bool rd = (access & GENERIC_READ) != 0;
    bool wr = (access & GENERIC_WRITE) != 0;
    if (rd && wr) oflags = O_RDWR;
    else if (wr) oflags = O_WRONLY;
    else oflags = O_RDONLY;
    switch (creation) {
        case CREATE_NEW: oflags |= O_CREAT | O_EXCL; break;
        case CREATE_ALWAYS: oflags |= O_CREAT | O_TRUNC; break;
        case OPEN_EXISTING: break;
        case OPEN_ALWAYS: oflags |= O_CREAT; break;
        case TRUNCATE_EXISTING: oflags |= O_TRUNC; break;
        default: SetLastError(ERROR_INVALID_PARAMETER); return INVALID_HANDLE_VALUE;
    }
    int fd = open(p.c_str(), oflags | O_CLOEXEC, 0644);
    if (fd < 0) { SetLastError(svcompat::ErrnoToWin32(errno)); return INVALID_HANDLE_VALUE; }
    auto* f = new SvFile{fd, (flags & FILE_FLAG_DELETE_ON_CLOSE) != 0, p};
    if (flags & FILE_FLAG_SEQUENTIAL_SCAN) posix_fadvise(fd, 0, 0, POSIX_FADV_SEQUENTIAL);
    if (flags & FILE_FLAG_RANDOM_ACCESS) posix_fadvise(fd, 0, 0, POSIX_FADV_RANDOM);
    return (HANDLE)f;
}

BOOL ReadFile(HANDLE h, void* buf, DWORD toRead, DWORD* outRead, LPOVERLAPPED) {
    auto* f = (SvFile*)h;
    if (!f || f->fd < 0) { SetLastError(ERROR_INVALID_HANDLE); return FALSE; }
    ssize_t n = read(f->fd, buf, toRead);
    if (n < 0) { SetLastError(svcompat::ErrnoToWin32(errno)); return FALSE; }
    if (outRead) *outRead = (DWORD)n;
    return TRUE;
}

BOOL WriteFile(HANDLE h, const void* buf, DWORD toWrite, DWORD* written, LPOVERLAPPED) {
    auto* f = (SvFile*)h;
    if (!f || f->fd < 0) { SetLastError(ERROR_INVALID_HANDLE); return FALSE; }
    ssize_t n = write(f->fd, buf, toWrite);
    if (n < 0) { SetLastError(svcompat::ErrnoToWin32(errno)); return FALSE; }
    if (written) *written = (DWORD)n;
    return TRUE;
}

BOOL CloseHandle(HANDLE h) {
    if (!h || h == INVALID_HANDLE_VALUE) return TRUE;
    // Pseudo-handles from GetCurrentProcess/Thread, job objects, dummy thread handles
    intptr_t v = (intptr_t)h;
    if (v == -1 || v == -2 || v == 2) return TRUE;
    // Event handles are tagged (see CreateEventW)
    if ((v & 3) == 1) {
        // event object pointer stored with tag; untag
        extern void SvDestroyEvent(void*);
        SvDestroyEvent((void*)(v & ~(intptr_t)3));
        return TRUE;
    }
    // Mapping handles are tagged with 2
    if ((v & 3) == 2) {
        extern void SvDestroyMapping(void*);
        SvDestroyMapping((void*)(v & ~(intptr_t)3));
        return TRUE;
    }
    auto* f = (SvFile*)h;
    if (f->fd >= 0) close(f->fd);
    if (f->deleteOnClose && !f->path.empty()) unlink(f->path.c_str());
    delete f;
    return TRUE;
}

BOOL GetFileSizeEx(HANDLE h, PLARGE_INTEGER size) {
    auto* f = (SvFile*)h;
    if (!f || f->fd < 0 || !size) { SetLastError(ERROR_INVALID_HANDLE); return FALSE; }
    struct stat st;
    if (fstat(f->fd, &st) != 0) { SetLastError(svcompat::ErrnoToWin32(errno)); return FALSE; }
    size->QuadPart = st.st_size;
    return TRUE;
}

DWORD GetFileSize(HANDLE h, DWORD* high) {
    LARGE_INTEGER li;
    if (!GetFileSizeEx(h, &li)) return INVALID_FILE_ATTRIBUTES;
    if (high) *high = (DWORD)(li.QuadPart >> 32);
    return (DWORD)(li.QuadPart & 0xFFFFFFFF);
}

BOOL SetFilePointerEx(HANDLE h, LARGE_INTEGER dist, PLARGE_INTEGER newPos, DWORD method) {
    auto* f = (SvFile*)h;
    if (!f || f->fd < 0) { SetLastError(ERROR_INVALID_HANDLE); return FALSE; }
    int whence = (method == FILE_BEGIN) ? SEEK_SET : (method == FILE_CURRENT) ? SEEK_CUR : SEEK_END;
    off_t r = lseek(f->fd, (off_t)dist.QuadPart, whence);
    if (r < 0) { SetLastError(svcompat::ErrnoToWin32(errno)); return FALSE; }
    if (newPos) newPos->QuadPart = r;
    return TRUE;
}

BOOL SetEndOfFile(HANDLE h) {
    auto* f = (SvFile*)h;
    if (!f || f->fd < 0) { SetLastError(ERROR_INVALID_HANDLE); return FALSE; }
    off_t cur = lseek(f->fd, 0, SEEK_CUR);
    if (cur < 0 || ftruncate(f->fd, cur) != 0) { SetLastError(svcompat::ErrnoToWin32(errno)); return FALSE; }
    return TRUE;
}

BOOL GetFileTime(HANDLE h, FILETIME* create, FILETIME* access, FILETIME* write) {
    auto* f = (SvFile*)h;
    if (!f || f->fd < 0) { SetLastError(ERROR_INVALID_HANDLE); return FALSE; }
    struct stat st;
    if (fstat(f->fd, &st) != 0) { SetLastError(svcompat::ErrnoToWin32(errno)); return FALSE; }
    auto set = [](FILETIME* ft, const struct timespec& ts) {
        if (!ft) return;
        uint64_t ticks = svcompat::TimespecToFileTimeTicks(ts);
        ft->dwLowDateTime = (DWORD)(ticks & 0xFFFFFFFF);
        ft->dwHighDateTime = (DWORD)(ticks >> 32);
    };
    set(create, st.st_ctim);
    set(access, st.st_atim);
    set(write, st.st_mtim);
    return TRUE;
}

DWORD GetFileAttributesW(LPCWSTR path) {
    if (!path) return INVALID_FILE_ATTRIBUTES;
    std::string p = svcompat::ToPath(path);
    struct stat st;
    if (stat(p.c_str(), &st) != 0) { SetLastError(svcompat::ErrnoToWin32(errno)); return INVALID_FILE_ATTRIBUTES; }
    DWORD a = FILE_ATTRIBUTE_NORMAL;
    if (S_ISDIR(st.st_mode)) a = FILE_ATTRIBUTE_DIRECTORY;
    if (!(st.st_mode & S_IWUSR)) a |= FILE_ATTRIBUTE_READONLY;
    return a;
}

BOOL GetFileAttributesExW(LPCWSTR path, int, WIN32_FILE_ATTRIBUTE_DATA* out) {
    if (!path || !out) return FALSE;
    std::string p = svcompat::ToPath(path);
    struct stat st;
    if (stat(p.c_str(), &st) != 0) { SetLastError(svcompat::ErrnoToWin32(errno)); return FALSE; }
    std::memset(out, 0, sizeof(*out));
    out->dwFileAttributes = S_ISDIR(st.st_mode) ? FILE_ATTRIBUTE_DIRECTORY : FILE_ATTRIBUTE_NORMAL;
    out->nFileSizeHigh = (DWORD)((uint64_t)st.st_size >> 32);
    out->nFileSizeLow = (DWORD)((uint64_t)st.st_size & 0xFFFFFFFF);
    auto set = [](FILETIME& ft, const struct timespec& ts) {
        uint64_t ticks = svcompat::TimespecToFileTimeTicks(ts);
        ft.dwLowDateTime = (DWORD)(ticks & 0xFFFFFFFF);
        ft.dwHighDateTime = (DWORD)(ticks >> 32);
    };
    set(out->ftCreationTime, st.st_ctim);
    set(out->ftLastAccessTime, st.st_atim);
    set(out->ftLastWriteTime, st.st_mtim);
    return TRUE;
}

BOOL DeleteFileW(LPCWSTR path) {
    if (!path) return FALSE;
    std::string p = svcompat::ToPath(path);
    if (unlink(p.c_str()) != 0) { SetLastError(svcompat::ErrnoToWin32(errno)); return FALSE; }
    return TRUE;
}

BOOL CreateDirectoryW(LPCWSTR path, LPSECURITY_ATTRIBUTES) {
    if (!path) return FALSE;
    std::string p = svcompat::ToPath(path);
    if (mkdir(p.c_str(), 0755) != 0) { SetLastError(svcompat::ErrnoToWin32(errno)); return FALSE; }
    return TRUE;
}

DWORD GetFullPathNameW(LPCWSTR path, DWORD bufChars, LPWSTR buf, LPWSTR* filePart) {
    if (!path) return 0;
    std::string p = svcompat::ToPath(path);
    char resolved[PATH_MAX];
    if (!realpath(p.c_str(), resolved)) {
        // File may not exist yet: resolve parent + append name
        std::string abs = p;
        if (!p.empty() && p[0] != '/') {
            char cwd[PATH_MAX];
            if (getcwd(cwd, sizeof(cwd))) abs = std::string(cwd) + "/" + p;
        }
        std::snprintf(resolved, sizeof(resolved), "%s", abs.c_str());
    }
    std::wstring w = svcompat::FromPath(resolved);
    if (filePart) {
        size_t sep = w.find_last_of(L'/');
        *filePart = (sep == std::wstring::npos) ? buf : buf + sep + 1;
    }
    if (!buf || bufChars == 0) return (DWORD)w.size() + 1;
    if (w.size() + 1 > bufChars) return (DWORD)w.size() + 1;
    std::wmemcpy(buf, w.c_str(), w.size() + 1);
    return (DWORD)w.size();
}

DWORD GetTempPathW(DWORD bufChars, LPWSTR buf) {
    const std::wstring& d = svcompat::TempDir();
    if (!buf || bufChars == 0) return (DWORD)d.size() + 1;
    if (d.size() + 1 > bufChars) return (DWORD)d.size() + 1;
    std::wmemcpy(buf, d.c_str(), d.size() + 1);
    return (DWORD)d.size();
}

DWORD GetModuleFileNameW(HMODULE, LPWSTR buf, DWORD chars) {
    char exe[PATH_MAX];
    ssize_t n = readlink("/proc/self/exe", exe, sizeof(exe) - 1);
    if (n <= 0) { SetLastError(ERROR_INVALID_FUNCTION); return 0; }
    exe[n] = 0;
    std::wstring w = svcompat::FromPath(exe);
    if (!buf || chars == 0) return (DWORD)w.size();
    DWORD copy = (DWORD)std::min<size_t>(w.size(), chars - 1);
    std::wmemcpy(buf, w.c_str(), copy);
    buf[copy] = 0;
    return copy;
}

BOOL GetDiskFreeSpaceExW(LPCWSTR dir, PULARGE_INTEGER avail, PULARGE_INTEGER total, PULARGE_INTEGER free) {
    std::string p = dir ? svcompat::ToPath(dir) : ".";
    struct statvfs vfs;
    if (statvfs(p.c_str(), &vfs) != 0) { SetLastError(svcompat::ErrnoToWin32(errno)); return FALSE; }
    uint64_t fr = (uint64_t)vfs.f_bsize * vfs.f_bfree;
    uint64_t av = (uint64_t)vfs.f_bsize * vfs.f_bavail;
    uint64_t tt = (uint64_t)vfs.f_frsize * vfs.f_blocks;
    if (avail) avail->QuadPart = av;
    if (total) total->QuadPart = tt;
    if (free) free->QuadPart = fr;
    return TRUE;
}

BOOL DeviceIoControl(HANDLE h, DWORD code, void*, DWORD, void*, DWORD, DWORD* returned, LPOVERLAPPED) {
    if (returned) *returned = 0;
    if (code == FSCTL_SET_SPARSE) {
        // POSIX files are sparse by default; ftruncate-created holes stay holes.
        auto* f = (SvFile*)h;
        return (f && f->fd >= 0) ? TRUE : FALSE;
    }
    SetLastError(ERROR_INVALID_FUNCTION);
    return FALSE;
}

// ---------------------------------------------------------------------------
// File mapping
// ---------------------------------------------------------------------------
struct SvMapping {
    int fd = -1;          // -1 for anonymous
    size_t size = 0;
    bool writable = false;
    std::string name;     // named mappings (Local\...) kept process-local
};

static std::mutex g_mapNameMutex;
static std::map<std::wstring, SvMapping*> g_namedMaps;

HANDLE CreateFileMappingW(HANDLE hFile, LPSECURITY_ATTRIBUTES, DWORD protect,
                          DWORD sizeHigh, DWORD sizeLow, LPCWSTR name) {
    uint64_t size = ((uint64_t)sizeHigh << 32) | sizeLow;
    auto* m = new SvMapping();
    m->writable = (protect & PAGE_READWRITE) != 0;
    if (hFile && hFile != INVALID_HANDLE_VALUE) {
        auto* f = (SvFile*)hFile;
        m->fd = f->fd;
        if (size == 0) {
            struct stat st;
            if (fstat(m->fd, &st) != 0) { delete m; SetLastError(svcompat::ErrnoToWin32(errno)); return nullptr; }
            size = (size_t)st.st_size;
        }
    } else {
        m->fd = -1;
    }
    m->size = (size_t)size;
    if (name && *name) {
        m->name = svcompat::ToPath(name);
        std::lock_guard lk(g_mapNameMutex);
        // Reuse existing named mapping (Windows semantics: same name = same section)
        auto it = g_namedMaps.find(std::wstring(name));
        if (it != g_namedMaps.end()) {
            delete m;
            // tag pointer with 2
            return (HANDLE)((uintptr_t)it->second | 2);
        }
        g_namedMaps[std::wstring(name)] = m;
    }
    return (HANDLE)((uintptr_t)m | 2);
}

void SvDestroyMapping(void* p) {
    auto* m = (SvMapping*)p;
    if (!m->name.empty()) {
        std::lock_guard lk(g_mapNameMutex);
        g_namedMaps.erase(svcompat::FromPath(m->name));
    }
    delete m;
}

// View registry (addr -> length) so UnmapViewOfFile can munmap exactly.
static std::mutex g_viewMutex;
static std::map<const void*, size_t> g_views;

static void SvRegisterView(const void* p, size_t len) {
    std::lock_guard lk(g_viewMutex);
    g_views[p] = len;
}
bool SvUnmapView(const void* p) {
    std::lock_guard lk(g_viewMutex);
    auto it = g_views.find(p);
    if (it == g_views.end()) return false;
    munmap(const_cast<void*>(p), it->second);
    g_views.erase(it);
    return true;
}

void* MapViewOfFile(HANDLE hMap, DWORD access, DWORD offHigh, DWORD offLow, SIZE_T bytes) {
    if (!hMap) { SetLastError(ERROR_INVALID_HANDLE); return nullptr; }
    auto* m = (SvMapping*)((uintptr_t)hMap & ~(uintptr_t)3);
    uint64_t offset = ((uint64_t)offHigh << 32) | offLow;
    size_t len = bytes ? (size_t)bytes : (m->size - (size_t)offset);
    if (offset + len > m->size) { SetLastError(ERROR_INVALID_PARAMETER); return nullptr; }
    int prot = (access & FILE_MAP_WRITE) ? (PROT_READ | PROT_WRITE) : PROT_READ;
    if (m->fd < 0) {
        // Anonymous: fresh zero pages per view is NOT Windows semantics (views
        // share), but the core only maps anonymous sections once per handle.
        void* p = mmap(nullptr, len, prot, MAP_SHARED | MAP_ANONYMOUS, -1, 0);
        if (p == MAP_FAILED) { SetLastError(ERROR_NOT_ENOUGH_MEMORY); return nullptr; }
        SvRegisterView(p, len);
        return p;
    }
    long ps = sysconf(_SC_PAGESIZE);
    uint64_t alignedOff = offset & ~(uint64_t)(ps - 1);
    size_t delta = (size_t)(offset - alignedOff);
    void* p = mmap(nullptr, len + delta, prot, MAP_SHARED, m->fd, (off_t)alignedOff);
    if (p == MAP_FAILED) { SetLastError(ERROR_NOT_ENOUGH_MEMORY); return nullptr; }
    void* view = (char*)p + delta;
    SvRegisterView(view, len + delta); // unmap from page-aligned base
    // Store base for unmap: registry keyed by returned pointer needs base+len.
    {
        std::lock_guard lk(g_viewMutex);
        g_views.erase(view);
        g_views[view] = len + delta;
    }
    // Remember base offset for correct munmap
    extern void SvSetViewBase(const void*, void*);
    SvSetViewBase(view, p);
    return view;
}

static std::map<const void*, void*> g_viewBases;
void SvSetViewBase(const void* view, void* base) {
    std::lock_guard lk(g_viewMutex);
    g_viewBases[view] = base;
}

BOOL UnmapViewOfFile(const void* addr) {
    if (!addr) return FALSE;
    void* base = nullptr;
    size_t len = 0;
    {
        std::lock_guard lk(g_viewMutex);
        auto it = g_views.find(addr);
        if (it == g_views.end()) return FALSE;
        len = it->second;
        g_views.erase(it);
        auto bt = g_viewBases.find(addr);
        if (bt != g_viewBases.end()) { base = bt->second; g_viewBases.erase(bt); }
    }
    munmap(base ? base : const_cast<void*>(addr), len);
    return TRUE;
}

// ---------------------------------------------------------------------------
// Events
// ---------------------------------------------------------------------------
struct SvEvent {
    std::mutex m;
    std::condition_variable cv;
    bool signaled = false;
    bool manualReset = false;
};

HANDLE CreateEventW(LPSECURITY_ATTRIBUTES, BOOL manualReset, BOOL initialState, LPCWSTR) {
    auto* e = new SvEvent();
    e->manualReset = manualReset != FALSE;
    e->signaled = initialState != FALSE;
    return (HANDLE)((uintptr_t)e | 1);
}
void SvDestroyEvent(void* p) { delete (SvEvent*)p; }

BOOL SetEvent(HANDLE h) {
    if (!h) return FALSE;
    auto* e = (SvEvent*)((uintptr_t)h & ~(uintptr_t)3);
    {
        std::lock_guard lk(e->m);
        e->signaled = true;
    }
    e->cv.notify_all();
    return TRUE;
}
BOOL ResetEvent(HANDLE h) {
    if (!h) return FALSE;
    auto* e = (SvEvent*)((uintptr_t)h & ~(uintptr_t)3);
    std::lock_guard lk(e->m);
    e->signaled = false;
    return TRUE;
}
DWORD WaitForSingleObject(HANDLE h, DWORD ms) {
    if (!h) return WAIT_FAILED;
    auto* e = (SvEvent*)((uintptr_t)h & ~(uintptr_t)3);
    std::unique_lock lk(e->m);
    if (ms == INFINITE) {
        e->cv.wait(lk, [e] { return e->signaled; });
    } else if (ms == 0) {
        if (!e->signaled) return WAIT_TIMEOUT;
    } else {
        if (!e->cv.wait_for(lk, std::chrono::milliseconds(ms), [e] { return e->signaled; }))
            return WAIT_TIMEOUT;
    }
    if (!e->manualReset) e->signaled = false;
    return WAIT_OBJECT_0;
}

// ---------------------------------------------------------------------------
// COM stubs
// ---------------------------------------------------------------------------
HRESULT CoCreateInstance(REFCLSID clsid, IUnknown*, DWORD, REFIID iid, void** ppv) {
    if (!ppv) return E_POINTER;
    *ppv = nullptr;
    if (IsEqualGUID(clsid, CLSID_WICImagingFactory) || IsEqualGUID(clsid, CLSID_WICImagingFactory2)) {
        IWICImagingFactory* f = nullptr;
        HRESULT hr = SvCreateWICImagingFactory(&f);
        if (FAILED(hr)) return hr;
        // QueryInterface for the requested IID
        if (IsEqualGUID(iid, iid_of<IWICImagingFactory>()) || IsEqualGUID(iid, iid_of<IUnknown>())) {
            *ppv = f;
            return S_OK;
        }
        f->Release();
        return E_NOINTERFACE;
    }
    return REGDB_E_CLASSNOTREG;
}

// Memory-backed IStream
namespace {
class MemStream : public IStream {
public:
    MemStream(const uint8_t* data, size_t size, bool owns)
        : data_(data), size_(size), owns_(owns) {}
    ~MemStream() override { if (owns_) std::free(const_cast<uint8_t*>(data_)); }
    HRESULT QueryInterface(REFIID, void** ppv) override {
        if (!ppv) return E_POINTER;
        *ppv = static_cast<IStream*>(this); AddRef(); return S_OK;
    }
    ULONG AddRef() override { return ++ref_; }
    ULONG Release() override {
        ULONG r = --ref_;
        if (r == 0) delete this;
        return r;
    }
    HRESULT Read(void* buf, ULONG cb, ULONG* read) override {
        size_t n = std::min<size_t>(cb, size_ - pos_);
        std::memcpy(buf, data_ + pos_, n);
        pos_ += n;
        if (read) *read = (ULONG)n;
        return (n == cb) ? S_OK : S_FALSE;
    }
    HRESULT Write(const void*, ULONG, ULONG* w) override { if (w) *w = 0; return E_NOTIMPL; }
    HRESULT Seek(LONGLONG move, DWORD origin, ULONGLONG* newPos) override {
        int64_t base = (origin == 0) ? 0 : (origin == 1) ? (int64_t)pos_ : (int64_t)size_;
        int64_t np = base + move;
        if (np < 0 || np > (int64_t)size_) return E_INVALIDARG;
        pos_ = (size_t)np;
        if (newPos) *newPos = pos_;
        return S_OK;
    }
    HRESULT Stat(void*, DWORD) override { return E_NOTIMPL; }
    HRESULT Clone(IStream** out) override {
        if (!out) return E_POINTER;
        auto* c = new MemStream(data_, size_, false);
        c->pos_ = pos_;
        *out = c;
        return S_OK;
    }
private:
    const uint8_t* data_;
    size_t size_;
    size_t pos_ = 0;
    bool owns_;
    std::atomic<ULONG> ref_{1};
};
} // namespace

HRESULT CreateStreamOnHGlobal(HGLOBAL hMem, BOOL deleteOnRelease, IStream** out) {
    if (!out) return E_POINTER;
    if (!hMem) { *out = nullptr; return E_INVALIDARG; }
    // GlobalAlloc has no size tracking; the SVG path frees via GlobalFree on
    // failure only. Use malloc_usable_size for the length.
    size_t size = malloc_usable_size(hMem);
    *out = new MemStream((const uint8_t*)hMem, size, deleteOnRelease != FALSE);
    return S_OK;
}

IStream* SHCreateMemStream(const BYTE* data, UINT size) {
    if (!data || size == 0) return nullptr;
    void* copy = std::malloc(size);
    if (!copy) return nullptr;
    std::memcpy(copy, data, size);
    return new MemStream((const uint8_t*)copy, size, true);
}