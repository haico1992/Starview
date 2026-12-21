#pragma once
// ============================================================================
// sv_compat.h — Win32 compatibility layer for the Linux port (Phase 0)
// ----------------------------------------------------------------------------
// Provides the subset of Win32 types / constants / functions that the portable
// decode core (Starview/) actually uses, implemented on POSIX. Included from
// pch.h on non-Windows builds BEFORE any project header.
//
// Design rules:
//  * Keep core sources untouched wherever possible.
//  * WIC / COM interfaces are declared with their real method signatures but
//    every factory entry point returns E_NOTIMPL: native decoders (TurboJPEG,
//    Wuffs, libavif, libjxl, libwebp, MiniTiff, ...) cover the format matrix;
//    WIC-only paths (HEIC via Windows extensions, shell thumbnails, SVG-D2D)
//    fail gracefully and are replaced in later phases (libheif, ...).
//  * SEH (__try/__except) is rewritten at the few call sites instead of
//    emulated: POSIX mmap reads of truncated files raise SIGBUS, which the
//    harness installs a handler for (later: sigsetjmp guard in MappedFile).
// ============================================================================

#ifndef SV_COMPAT_H
#define SV_COMPAT_H

#ifdef _WIN32
#error "sv_compat.h must only be included on non-Windows builds"
#endif

// MSVC calling-convention keyword used in a few MSVC-shaped typedefs;
// GCC/Clang on x86_64 Linux have no equivalent and it must be empty.
#ifndef __stdcall
#define __stdcall
#endif

#include <cstdint>
#include <cstddef>
#include <cstring>
#include <cwchar>
#include <cstdlib>
#include <cstdio>
#include <cstdarg>
#include <cerrno>
#include <cmath>
#include <string>
#include <atomic>
#include <chrono>
#include <thread>
#include <mutex>
#include <condition_variable>
#include <list>
#include <algorithm>

#include <unistd.h>
#include <fcntl.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <sys/statvfs.h>
#include <sys/types.h>
#include <dirent.h>
#include <pthread.h>
#include <time.h>
#include <limits.h>

// ---------------------------------------------------------------------------
// Primitive types
// ---------------------------------------------------------------------------
typedef uint32_t DWORD;
typedef int32_t  LONG;
typedef uint32_t ULONG;
typedef uint64_t ULONGLONG;
typedef int64_t  LONGLONG;
typedef uint64_t DWORDLONG;
typedef uint64_t ULONG_PTR;
typedef uint64_t DWORD_PTR;
typedef size_t   SIZE_T;
typedef int      BOOL;
typedef unsigned char BYTE;
typedef uint16_t WORD;
typedef uint32_t UINT;
// libraw/libraw_types.h (Linux) also does `typedef long long INT64;` /
// `unsigned long long UINT64;` — match it so the two typedefs are the same
// type and C++ permits the repeat (int64_t is `long` on LP64 and would clash).
#ifdef _WIN32
typedef uint64_t UINT64;
typedef int64_t INT64;
#else
typedef unsigned long long UINT64;
typedef long long INT64;
#endif
typedef int      INT;
typedef uint16_t USHORT;
typedef wchar_t  WCHAR;
typedef wchar_t* LPWSTR;
typedef const wchar_t* LPCWSTR;
typedef char*    LPSTR;
typedef const char* LPCSTR;
typedef void*    PVOID;
typedef void*    LPVOID;
typedef const void* LPCVOID;
typedef void*    HANDLE;
typedef void*    HMODULE;
typedef void*    HGLOBAL;
typedef void*    HWND;
typedef void*    HMONITOR;
typedef void*    HDC;
typedef void*    HBITMAP;
typedef void*    HCURSOR;
typedef void*    HICON;
typedef void*    HIMC;
typedef uint32_t WPARAM;
typedef int64_t  LPARAM;
typedef int64_t  LRESULT;
typedef int32_t  HRESULT;
typedef DWORD    COLORREF;
typedef unsigned int UINT_PTR;

// jpeglib.h expects `boolean` when HAVE_BOOLEAN is defined. Linux libjpeg-turbo
// defines it as int in jmorecfg.h, so we must match (a 1-byte boolean changes
// struct layout and triggers "JPEG parameter struct mismatch" at runtime).
typedef int boolean;

#ifndef TRUE
#define TRUE 1
#endif
#ifndef FALSE
#define FALSE 0
#endif
#ifndef MAX_PATH
#define MAX_PATH 260
#endif
#define WINAPI
#define CALLBACK
#define APIENTRY
#define IN
#define OUT
#define OPTIONAL
#define CONST const
#define VOID void
#define DECLSPEC_IMPORT
#define DECLSPEC_SELECTANY

#define MAXUINT32 0xFFFFFFFFu

// ---------------------------------------------------------------------------
// HRESULT
// ---------------------------------------------------------------------------
#define S_OK            ((HRESULT)0x00000000L)
#define S_FALSE         ((HRESULT)0x00000001L)
#define E_NOTIMPL       ((HRESULT)0x80004001L)
#define E_NOINTERFACE   ((HRESULT)0x80004002L)
#define E_POINTER       ((HRESULT)0x80004003L)
#define E_ABORT         ((HRESULT)0x80004004L)
#define E_FAIL          ((HRESULT)0x80004005L)
#define E_UNEXPECTED    ((HRESULT)0x8000FFFFL)
#define E_INVALIDARG    ((HRESULT)0x80070057L)
#define E_OUTOFMEMORY   ((HRESULT)0x8007000EL)
#define E_PENDING       ((HRESULT)0x8000000AL)
#define E_ACCESSDENIED  ((HRESULT)0x80070005L)
#define E_HANDLE        ((HRESULT)0x80070006L)
#define CLASS_E_NOAGGREGATION ((HRESULT)0x80040110L)
#define REGDB_E_CLASSNOTREG   ((HRESULT)0x80040154L)
#define CO_E_NOTINITIALIZED   ((HRESULT)0x800401F0L)

#define SUCCEEDED(hr) (((HRESULT)(hr)) >= 0)
#define FAILED(hr)    (((HRESULT)(hr)) < 0)
#define HRESULT_CODE(hr) ((hr) & 0xFFFF)
#define HRESULT_FACILITY(hr) (((hr) >> 16) & 0x1FFF)
#define HRESULT_SEVERITY(hr) (((hr) >> 31) & 0x1)
#define MAKE_HRESULT(sev, fac, code) \
    ((HRESULT)(((uint32_t)(sev) << 31) | ((uint32_t)(fac) << 16) | ((uint32_t)(code))))
#define HRESULT_FROM_WIN32(x) \
    ((HRESULT)((x) <= 0 ? (x) : (((x) & 0x0000FFFF) | 0x80070000L)))

#define WINCODEC_ERR_COMPONENTNOTFOUND ((HRESULT)0x88982F50L)
#define WINCODEC_ERR_CODECNOTHANDLED   ((HRESULT)0x88982F03L)
#define WINCODEC_ERR_UNSUPPORTEDPIXELFORMAT ((HRESULT)0x88982F80L)
#define MF_E_TOPO_CODEC_NOT_FOUND      ((HRESULT)0xC00D5212L)

// Win32 error codes used by the core
#define ERROR_SUCCESS            0L
#define ERROR_INVALID_FUNCTION   1L
#define ERROR_FILE_NOT_FOUND     2L
#define ERROR_PATH_NOT_FOUND     3L
#define ERROR_ACCESS_DENIED      5L
#define ERROR_INVALID_HANDLE     6L
#define ERROR_NOT_ENOUGH_MEMORY  8L
#define ERROR_INVALID_PARAMETER  87L
#define ERROR_INSUFFICIENT_BUFFER 122L
#define ERROR_ALREADY_EXISTS     183L
#define ERROR_READ_FAULT         30L
#define ERROR_BUSY               170L
#define ERROR_SWAPERROR          999L
#define ERROR_NO_MORE_FILES      18L
#define INVALID_FILE_SIZE        ((DWORD)0xFFFFFFFF)

#define STATUS_IN_PAGE_ERROR     ((DWORD)0xC0000006L)
#define EXCEPTION_IN_PAGE_ERROR  ((DWORD)0xC0000006L)
#define EXCEPTION_EXECUTE_HANDLER 1
#define EXCEPTION_CONTINUE_SEARCH 0

// ---------------------------------------------------------------------------
// Structs
// ---------------------------------------------------------------------------
typedef union _LARGE_INTEGER {
    struct { DWORD LowPart; LONG HighPart; } u;
    LONGLONG QuadPart;
} LARGE_INTEGER, *PLARGE_INTEGER;

typedef union _ULARGE_INTEGER {
    struct { DWORD LowPart; DWORD HighPart; } u;
    ULONGLONG QuadPart;
} ULARGE_INTEGER, *PULARGE_INTEGER;

typedef struct _FILETIME {
    DWORD dwLowDateTime;
    DWORD dwHighDateTime;
} FILETIME, *PFILETIME;

typedef struct _SYSTEMTIME {
    WORD wYear, wMonth, wDayOfWeek, wDay, wHour, wMinute, wSecond, wMilliseconds;
} SYSTEMTIME, *PSYSTEMTIME;

typedef struct _MEMORYSTATUSEX {
    DWORD dwLength;
    DWORD dwMemoryLoad;
    DWORDLONG ullTotalPhys;
    DWORDLONG ullAvailPhys;
    DWORDLONG ullTotalPageFile;
    DWORDLONG ullAvailPageFile;
    DWORDLONG ullTotalVirtual;
    DWORDLONG ullAvailVirtual;
    DWORDLONG ullAvailExtendedVirtual;
} MEMORYSTATUSEX, *PMEMORYSTATUSEX;

typedef struct _SYSTEM_INFO {
    WORD wProcessorArchitecture;
    WORD wReserved;
    DWORD dwPageSize;
    PVOID lpMinimumApplicationAddress;
    PVOID lpMaximumApplicationAddress;
    DWORD_PTR dwActiveProcessorMask;
    DWORD dwNumberOfProcessors;
    DWORD dwProcessorType;
    DWORD dwAllocationGranularity;
    WORD wProcessorLevel;
    WORD wProcessorRevision;
} SYSTEM_INFO, *PSYSTEM_INFO;

typedef struct _GUID {
    uint32_t Data1;
    uint16_t Data2;
    uint16_t Data3;
    uint8_t  Data4[8];
} GUID, IID, CLSID;
typedef const GUID& REFGUID;
typedef const IID& REFIID;
typedef const CLSID& REFCLSID;

inline bool IsEqualGUID(REFGUID a, REFGUID b) { return std::memcmp(&a, &b, sizeof(GUID)) == 0; }
inline bool InlineIsEqualGUID(REFGUID a, REFGUID b) { return IsEqualGUID(a, b); }
inline bool operator==(REFGUID a, REFGUID b) { return IsEqualGUID(a, b); }

typedef struct tagPOINT { LONG x, y; } POINT;
typedef struct tagRECT { LONG left, top, right, bottom; } RECT;
typedef struct tagSIZE { LONG cx, cy; } SIZE;

typedef struct _WINDOWPLACEMENT {
    UINT length; UINT flags; UINT showCmd;
    POINT ptMinPosition; POINT ptMaxPosition; RECT rcNormalPosition;
} WINDOWPLACEMENT;

typedef struct _WIN32_FILE_ATTRIBUTE_DATA {
    DWORD dwFileAttributes;
    FILETIME ftCreationTime, ftLastAccessTime, ftLastWriteTime;
    DWORD nFileSizeHigh, nFileSizeLow;
} WIN32_FILE_ATTRIBUTE_DATA;

typedef struct _WIN32_MEMORY_RANGE_ENTRY {
    PVOID VirtualAddress;
    SIZE_T NumberOfBytes;
} WIN32_MEMORY_RANGE_ENTRY, *PWIN32_MEMORY_RANGE_ENTRY;

typedef struct _BITMAP {
    LONG bmType, bmWidth, bmHeight, bmWidthBytes;
    WORD bmPlanes, bmBitsPixel;
    PVOID bmBits;
} BITMAP;

typedef struct _PROCESS_MEMORY_COUNTERS {
    DWORD cb;
    DWORD PageFaultCount;
    SIZE_T PeakWorkingSetSize;
    SIZE_T WorkingSetSize;
    SIZE_T QuotaPeakPagedPoolUsage;
    SIZE_T QuotaPagedPoolUsage;
    SIZE_T QuotaPeakNonPagedPoolUsage;
    SIZE_T QuotaNonPagedPoolUsage;
    SIZE_T PagefileUsage;
    SIZE_T PeakPagefileUsage;
} PROCESS_MEMORY_COUNTERS;

typedef struct _OVERLAPPED {
    ULONG_PTR Internal, InternalHigh;
    union { struct { DWORD Offset, OffsetHigh; } s; PVOID Pointer; } u;
    HANDLE hEvent;
} OVERLAPPED, *LPOVERLAPPED;

typedef struct _SECURITY_ATTRIBUTES {
    DWORD nLength; PVOID lpSecurityDescriptor; BOOL bInheritHandle;
} SECURITY_ATTRIBUTES, *LPSECURITY_ATTRIBUTES;

// ---------------------------------------------------------------------------
// File / mapping constants
// ---------------------------------------------------------------------------
#define INVALID_HANDLE_VALUE ((HANDLE)(intptr_t)-1)
#define INVALID_FILE_ATTRIBUTES ((DWORD)-1)

#define GENERIC_READ    0x80000000u
#define GENERIC_WRITE   0x40000000u
#define FILE_SHARE_READ   0x00000001u
#define FILE_SHARE_WRITE  0x00000002u
#define FILE_SHARE_DELETE 0x00000004u
#define CREATE_NEW    1
#define CREATE_ALWAYS 2
#define OPEN_EXISTING 3
#define OPEN_ALWAYS   4
#define TRUNCATE_EXISTING 5

#define FILE_ATTRIBUTE_READONLY  0x00000001u
#define FILE_ATTRIBUTE_HIDDEN    0x00000002u
#define FILE_ATTRIBUTE_SYSTEM    0x00000004u
#define FILE_ATTRIBUTE_DIRECTORY 0x00000010u
#define FILE_ATTRIBUTE_ARCHIVE   0x00000020u
#define FILE_ATTRIBUTE_NORMAL    0x00000080u
#define FILE_ATTRIBUTE_TEMPORARY 0x00000100u

#define FILE_FLAG_WRITE_THROUGH     0x80000000u
#define FILE_FLAG_OVERLAPPED        0x40000000u
#define FILE_FLAG_NO_BUFFERING      0x20000000u
#define FILE_FLAG_RANDOM_ACCESS     0x10000000u
#define FILE_FLAG_SEQUENTIAL_SCAN   0x08000000u
#define FILE_FLAG_DELETE_ON_CLOSE   0x04000000u
#define FILE_FLAG_BACKUP_SEMANTICS  0x02000000u

#define PAGE_READONLY  0x02
#define PAGE_READWRITE 0x04
#define FILE_MAP_READ  0x0004
#define FILE_MAP_WRITE 0x0002
#define SEC_RESERVE    0x04000000u

#define MEM_COMMIT   0x1000
#define MEM_RESERVE  0x2000
#define MEM_DECOMMIT 0x4000
#define MEM_RELEASE  0x8000

#define FILE_BEGIN   0
#define FILE_CURRENT 1
#define FILE_END     2

#define WAIT_OBJECT_0 0u
#define WAIT_TIMEOUT  258u
#define WAIT_FAILED   0xFFFFFFFFu
#define INFINITE      0xFFFFFFFFu

#define GMEM_MOVEABLE 0x0002
#define GMEM_ZEROINIT 0x0040

#define CP_UTF8 65001

#define SM_CXSCREEN 0
#define SM_CYSCREEN 1

#define THREAD_PRIORITY_BELOW_NORMAL (-1)
#define THREAD_PRIORITY_NORMAL 0

#define VK_ESCAPE 0x1B
#define VK_SPACE  0x20
#define VK_PRIOR  0x21
#define VK_NEXT   0x22
#define VK_END    0x23
#define VK_HOME   0x24
#define VK_LEFT   0x25
#define VK_UP     0x26
#define VK_RIGHT  0x27
#define VK_DOWN   0x28
#define VK_DELETE 0x2E
#define VK_RETURN 0x0D
#define VK_F1     0x70
#define VK_F11    0x7A
#define VK_F12    0x7B

#define WM_APP 0x8000

#define _TRUNCATE ((size_t)-1)
#define _countof(a) (sizeof(a) / sizeof((a)[0]))

// ---------------------------------------------------------------------------
// Internal helpers
// ---------------------------------------------------------------------------
namespace svcompat {

// UTF-32 (wchar_t on Linux) <-> UTF-8 conversion. Returns chars written,
// excluding the null terminator; 0 on error. Never writes past dstChars-1.
size_t WideToUtf8Buf(const wchar_t* src, size_t srcChars, char* dst, size_t dstChars);
size_t Utf8ToWideBuf(const char* src, size_t srcChars, wchar_t* dst, size_t dstChars);

// wstring (UTF-32) -> filesystem path (UTF-8 std::string)
std::string ToPath(std::wstring_view w);
std::wstring FromPath(std::string_view s);

// MSVC-compatible vswprintf: rewrites %s -> %ls (MSVC wide printf semantics).
int MsvcVswprintf(wchar_t* buf, size_t chars, const wchar_t* fmt, va_list ap);

// FILETIME epoch: 1601-01-01, 100ns ticks.
inline constexpr uint64_t kUnixEpochTicks = 116444736000000000ULL;
uint64_t TimespecToFileTimeTicks(const struct timespec& ts);
void FileTimeToTimespec(const FILETIME& ft, struct timespec& ts);

// errno -> Win32 error code (subset)
DWORD ErrnoToWin32(int e);

// Registered "window message" sink: the SDL3 layer (Phase 2) installs a real
// pump; headless builds use the default no-op. PostMessageW returns TRUE.
using PostMessageSink = bool(*)(HWND, UINT, WPARAM, LPARAM);
void SetPostMessageSink(PostMessageSink sink);

// Tracked anonymous mapping registry for VirtualAlloc emulation.
void* VirtualAllocImpl(void* addr, size_t size, DWORD type, DWORD protect);
bool VirtualFreeImpl(void* addr, size_t size, DWORD type);

// Temp directory (UTF-32), trailing separator included.
const std::wstring& TempDir();

// Screen metrics fallback (headless): 2560x1600 matches the dev panel.
int SystemMetric(int index);

} // namespace svcompat

// ---------------------------------------------------------------------------
// String / conversion functions
// ---------------------------------------------------------------------------
inline int MultiByteToWideChar(UINT cp, DWORD flags, const char* src, int srcLen,
                               wchar_t* dst, int dstChars) {
    (void)cp; (void)flags;
    if (!src || srcLen == 0) return 0;
    // Win32 semantics: srcLen < 0 means null-terminated input, and the returned
    // character count INCLUDES the null terminator. With an explicit length the
    // output is NOT null-terminated and the count is exactly what was written.
    const bool includeNull = (srcLen < 0);
    const size_t n = includeNull ? std::strlen(src) : (size_t)srcLen;
    auto nextCp = [&](size_t i, uint32_t& cpOut, size_t& adv) {
        unsigned char c = (unsigned char)src[i];
        if (c < 0x80) { cpOut = c; adv = 1; }
        else if ((c & 0xE0) == 0xC0 && i + 1 < n) {
            cpOut = (c & 0x1F) << 6 | ((unsigned char)src[i+1] & 0x3F); adv = 2;
        } else if ((c & 0xF0) == 0xE0 && i + 2 < n) {
            cpOut = ((c & 0x0F) << 12) | (((unsigned char)src[i+1] & 0x3F) << 6) | ((unsigned char)src[i+2] & 0x3F); adv = 3;
        } else if ((c & 0xF8) == 0xF0 && i + 3 < n) {
            cpOut = ((c & 0x07) << 18) | (((unsigned char)src[i+1] & 0x3F) << 12) |
                    (((unsigned char)src[i+2] & 0x3F) << 6) | ((unsigned char)src[i+3] & 0x3F); adv = 4;
        } else { cpOut = 0xFFFD; adv = 1; }
    };
    if (!dst || dstChars <= 0) {
        size_t count = 0;
        for (size_t i = 0; i < n; ) { uint32_t c; size_t a; nextCp(i, c, a); i += a; ++count; }
        return (int)(count + (includeNull ? 1 : 0));
    }
    size_t out = 0;
    for (size_t i = 0; i < n; ) {
        uint32_t c; size_t a; nextCp(i, c, a); i += a;
        size_t need = 1 + ((includeNull && i == n) ? 1 : 0);
        if (out + need > (size_t)dstChars) return 0; // insufficient buffer
        dst[out++] = (wchar_t)c;
    }
    if (includeNull) dst[out++] = L'\0';
    return (int)out;
}

inline int WideCharToMultiByte(UINT cp, DWORD flags, const wchar_t* src, int srcLen,
                               char* dst, int dstChars, const char* def, BOOL* usedDef) {
    (void)cp; (void)flags; (void)def;
    if (usedDef) *usedDef = FALSE;
    if (!src || srcLen == 0) return 0;
    // Win32 semantics: srcLen < 0 means null-terminated input, and the returned
    // character count INCLUDES the null terminator.
    bool includeNull = (srcLen < 0);
    size_t n = includeNull ? std::wcslen(src) : (size_t)srcLen;
    if (!dst || dstChars <= 0) {
        size_t bytes = 0;
        for (size_t i = 0; i < n; ++i) {
            uint32_t c = (uint32_t)src[i];
            bytes += (c < 0x80) ? 1 : (c < 0x800) ? 2 : (c < 0x10000) ? 3 : 4;
        }
        return (int)(bytes + (includeNull ? 1 : 0));
    }
    // Write at most n characters (never read past srcLen), null-terminate only
    // when the caller asked for it (srcLen < 0) — matches Win32 exactly.
    size_t out = 0;
    for (size_t i = 0; i < n; ++i) {
        uint32_t c = (uint32_t)src[i];
        char enc[4]; size_t k;
        if (c < 0x80) { enc[0] = (char)c; k = 1; }
        else if (c < 0x800) { enc[0] = (char)(0xC0|(c>>6)); enc[1] = (char)(0x80|(c&0x3F)); k = 2; }
        else if (c < 0x10000) { enc[0] = (char)(0xE0|(c>>12)); enc[1] = (char)(0x80|((c>>6)&0x3F)); enc[2] = (char)(0x80|(c&0x3F)); k = 3; }
        else { enc[0] = (char)(0xF0|(c>>18)); enc[1] = (char)(0x80|((c>>12)&0x3F)); enc[2] = (char)(0x80|((c>>6)&0x3F)); enc[3] = (char)(0x80|(c&0x3F)); k = 4; }
        size_t need = k + ((includeNull && i + 1 == n) ? 1 : 0);
        if (out + need > (size_t)dstChars) return 0; // insufficient buffer
        std::memcpy(dst + out, enc, k);
        out += k;
    }
    if (includeNull) dst[out++] = '\0';
    return (int)out;
}

// Secure CRT printf variants. The template form swprintf_s(buf, fmt, ...)
// deduces the array size; explicit-size form swprintf_s(buf, size, fmt, ...).
// NOTE: MSVC wide printf treats %s as wchar_t*; glibc treats it as char*.
// svcompat::MsvcVswprintf rewrites %s -> %ls for source compatibility.
template <size_t N>
inline int swprintf_s(wchar_t (&buf)[N], const wchar_t* fmt, ...) {
    va_list ap; va_start(ap, fmt);
    int r = svcompat::MsvcVswprintf(buf, N, fmt, ap);
    va_end(ap);
    return r;
}
inline int swprintf_s(wchar_t* buf, size_t n, const wchar_t* fmt, ...) {
    va_list ap; va_start(ap, fmt);
    int r = svcompat::MsvcVswprintf(buf, n, fmt, ap);
    va_end(ap);
    return r;
}
template <size_t N>
inline int _snwprintf_s(wchar_t (&buf)[N], size_t, size_t, const wchar_t* fmt, ...) {
    va_list ap; va_start(ap, fmt);
    int r = svcompat::MsvcVswprintf(buf, N, fmt, ap);
    va_end(ap);
    return r;
}
template <size_t N>
inline int wcscpy_s(wchar_t (&dst)[N], const wchar_t* src) {
    if (!src) return EINVAL;
    size_t n = std::wcslen(src);
    if (n >= N) return ERANGE;
    std::wmemcpy(dst, src, n + 1);
    return 0;
}
inline int wcscpy_s(wchar_t* dst, size_t n, const wchar_t* src) {
    if (!dst || !src || n == 0) return EINVAL;
    size_t l = std::wcslen(src);
    if (l >= n) return ERANGE;
    std::wmemcpy(dst, src, l + 1);
    return 0;
}
inline int _wcsicmp(const wchar_t* a, const wchar_t* b) {
    while (*a && *b) {
        wchar_t ca = (*a >= L'A' && *a <= L'Z') ? (*a + 32) : *a;
        wchar_t cb = (*b >= L'A' && *b <= L'Z') ? (*b + 32) : *b;
        if (ca != cb) return (ca < cb) ? -1 : 1;
        ++a; ++b;
    }
    return (*a == *b) ? 0 : (*a ? 1 : -1);
}
inline int _wcsnicmp(const wchar_t* a, const wchar_t* b, size_t n) {
    for (size_t i = 0; i < n; ++i) {
        wchar_t ca = (a[i] >= L'A' && a[i] <= L'Z') ? (a[i] + 32) : a[i];
        wchar_t cb = (b[i] >= L'A' && b[i] <= L'Z') ? (b[i] + 32) : b[i];
        if (ca != cb) return (ca < cb) ? -1 : 1;
        if (!a[i]) return 0;
    }
    return 0;
}
template <size_t N>
inline int wcsncpy_s(wchar_t (&dst)[N], const wchar_t* src, size_t count) {
    if (!src) return EINVAL;
    size_t n = std::wcslen(src);
    if (count != _TRUNCATE && n > count) return ERANGE;
    size_t copy = (count == _TRUNCATE) ? (std::min)(n, N - 1) : (std::min)(n, count);
    if (copy >= N) copy = N - 1;
    std::wmemcpy(dst, src, copy);
    dst[copy] = 0;
    return 0;
}
inline int wcsncpy_s(wchar_t* dst, size_t dstChars, const wchar_t* src, size_t count) {
    if (!dst || !src || dstChars == 0) return EINVAL;
    size_t n = std::wcslen(src);
    if (count != _TRUNCATE && n > count) return ERANGE;
    size_t copy = (count == _TRUNCATE) ? (std::min)(n, dstChars - 1) : (std::min)(n, count);
    if (copy >= dstChars) copy = dstChars - 1;
    std::wmemcpy(dst, src, copy);
    dst[copy] = 0;
    return 0;
}
// sscanf_s: MSVC secure scanf; for the numeric-only formats the core uses it
// is equivalent to sscanf.
#define sscanf_s sscanf
inline int _wfopen_s(FILE** f, const wchar_t* path, const wchar_t* mode) {
    if (!f || !path || !mode) return EINVAL;
    std::string p = svcompat::ToPath(path);
    std::string m = svcompat::ToPath(mode);
    *f = std::fopen(p.c_str(), m.c_str());
    return (*f) ? 0 : errno;
}
#define _fseeki64 fseeko
#define _ftelli64 ftello
// MSVC __int64 keyword
#define __int64 long long

// ---------------------------------------------------------------------------
// Aligned allocation (MSVC CRT)
// ---------------------------------------------------------------------------
inline void* _aligned_malloc(size_t size, size_t align) {
    if (align < sizeof(void*)) align = sizeof(void*);
    void* p = nullptr;
    if (posix_memalign(&p, align, size) != 0) return nullptr;
    return p;
}
inline void _aligned_free(void* p) { std::free(p); }
inline void* _aligned_realloc(void* p, size_t size, size_t align) {
    // MSVC semantics: contents preserved up to min(old,new). Core only uses
    // malloc/free; provide a safe copy-realloc for completeness.
    void* n = _aligned_malloc(size, align);
    if (n && p) { std::memcpy(n, p, size); std::free(p); } // note: old size unknown; callers must not rely on shrink preservation
    return n;
}

// ---------------------------------------------------------------------------
// Memory status / system info
// ---------------------------------------------------------------------------
inline BOOL GlobalMemoryStatusEx(MEMORYSTATUSEX* ms) {
    if (!ms || ms->dwLength < sizeof(MEMORYSTATUSEX)) return FALSE;
    long pages = sysconf(_SC_PHYS_PAGES);
    long avail = sysconf(_SC_AVPHYS_PAGES);
    long ps = sysconf(_SC_PAGESIZE);
    if (pages <= 0 || ps <= 0) return FALSE;
    ms->ullTotalPhys = (DWORDLONG)pages * (DWORDLONG)ps;
    ms->ullAvailPhys = (avail > 0) ? (DWORDLONG)avail * (DWORDLONG)ps : ms->ullTotalPhys / 4;
    ms->dwMemoryLoad = (DWORD)(100 - (ms->ullAvailPhys * 100 / ms->ullTotalPhys));
    ms->ullTotalPageFile = ms->ullTotalPhys;
    ms->ullAvailPageFile = ms->ullAvailPhys;
    ms->ullTotalVirtual = ms->ullTotalPhys;
    ms->ullAvailVirtual = ms->ullAvailPhys;
    ms->ullAvailExtendedVirtual = 0;
    return TRUE;
}

inline void GetSystemInfo(SYSTEM_INFO* si) {
    if (!si) return;
    std::memset(si, 0, sizeof(*si));
    si->dwPageSize = (DWORD)sysconf(_SC_PAGESIZE);
    si->dwNumberOfProcessors = (DWORD)std::thread::hardware_concurrency();
    if (si->dwNumberOfProcessors == 0) si->dwNumberOfProcessors = 1;
    si->dwAllocationGranularity = si->dwPageSize;
}

inline DWORD GetTickCount64() {
    using namespace std::chrono;
    return (DWORD)duration_cast<milliseconds>(steady_clock::now().time_since_epoch()).count();
}
inline ULONGLONG GetTickCount64ULL() { return GetTickCount64(); }

inline BOOL QueryPerformanceCounter(LARGE_INTEGER* li) {
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    li->QuadPart = (LONGLONG)ts.tv_sec * 1000000000LL + ts.tv_nsec;
    return TRUE;
}
inline BOOL QueryPerformanceFrequency(LARGE_INTEGER* li) { li->QuadPart = 1000000000LL; return TRUE; }

inline void Sleep(DWORD ms) {
    struct timespec ts { (time_t)(ms / 1000), (long)(ms % 1000) * 1000000L };
    nanosleep(&ts, nullptr);
}

inline DWORD GetLastError() { return svcompat::ErrnoToWin32(errno); }
inline void SetLastError(DWORD e) { (void)e; /* errno is the source of truth */ }

inline DWORD GetCurrentProcessId() { return (DWORD)getpid(); }
inline DWORD GetCurrentThreadId() { return (DWORD)(uintptr_t)pthread_self(); }
inline HANDLE GetCurrentProcess() { return (HANDLE)(intptr_t)-1; }
inline HANDLE GetCurrentThread() { return (HANDLE)(intptr_t)-2; }

inline BOOL SetThreadPriority(HANDLE, int prio) {
    // Best-effort: nice the calling thread via setpriority is process-wide on
    // Linux; use pthread scheduling when available, else no-op.
    (void)prio;
    return TRUE;
}

inline int GetSystemMetrics(int index) { return svcompat::SystemMetric(index); }

// ---------------------------------------------------------------------------
// Virtual memory (reserve / commit / decommit emulation)
// ---------------------------------------------------------------------------
inline void* VirtualAlloc(void* addr, size_t size, DWORD type, DWORD protect) {
    return svcompat::VirtualAllocImpl(addr, size, type, protect);
}
inline BOOL VirtualFree(void* addr, size_t size, DWORD type) {
    return svcompat::VirtualFreeImpl(addr, size, type) ? TRUE : FALSE;
}

// ---------------------------------------------------------------------------
// File API
// ---------------------------------------------------------------------------
HANDLE CreateFileW(LPCWSTR path, DWORD access, DWORD share,
                   LPSECURITY_ATTRIBUTES sa, DWORD creation, DWORD flags,
                   HANDLE templateFile);
BOOL ReadFile(HANDLE h, void* buf, DWORD toRead, DWORD* read, LPOVERLAPPED ov);
BOOL WriteFile(HANDLE h, const void* buf, DWORD toWrite, DWORD* written, LPOVERLAPPED ov);
BOOL CloseHandle(HANDLE h);
BOOL GetFileSizeEx(HANDLE h, PLARGE_INTEGER size);
DWORD GetFileSize(HANDLE h, DWORD* high);
BOOL SetFilePointerEx(HANDLE h, LARGE_INTEGER dist, PLARGE_INTEGER newPos, DWORD method);
BOOL SetEndOfFile(HANDLE h);
BOOL GetFileTime(HANDLE h, FILETIME* create, FILETIME* access, FILETIME* write);
DWORD GetFileAttributesW(LPCWSTR path);
BOOL GetFileAttributesExW(LPCWSTR path, int infoLevel, WIN32_FILE_ATTRIBUTE_DATA* out);
BOOL DeleteFileW(LPCWSTR path);
BOOL CreateDirectoryW(LPCWSTR path, LPSECURITY_ATTRIBUTES sa);
DWORD GetFullPathNameW(LPCWSTR path, DWORD bufChars, LPWSTR buf, LPWSTR* filePart);
DWORD GetTempPathW(DWORD bufChars, LPWSTR buf);
DWORD GetModuleFileNameW(HMODULE mod, LPWSTR buf, DWORD chars);
BOOL GetDiskFreeSpaceExW(LPCWSTR dir, PULARGE_INTEGER avail, PULARGE_INTEGER total, PULARGE_INTEGER free);
BOOL DeviceIoControl(HANDLE h, DWORD code, void* inBuf, DWORD inSize,
                     void* outBuf, DWORD outSize, DWORD* returned, LPOVERLAPPED ov);

#define FSCTL_SET_SPARSE 0x000900C4u
#define GetFileExInfoStandard 0

// File mapping
HANDLE CreateFileMappingW(HANDLE hFile, LPSECURITY_ATTRIBUTES sa, DWORD protect,
                          DWORD sizeHigh, DWORD sizeLow, LPCWSTR name);
void* MapViewOfFile(HANDLE hMap, DWORD access, DWORD offHigh, DWORD offLow, SIZE_T bytes);
BOOL UnmapViewOfFile(const void* addr);

// Global memory (used by SVG/stream paths)
inline HGLOBAL GlobalAlloc(UINT flags, size_t bytes) {
    (void)flags;
    return std::calloc(1, bytes ? bytes : 1);
}
inline void* GlobalLock(HGLOBAL h) { return h; }
inline BOOL GlobalUnlock(HGLOBAL) { return TRUE; }
inline HGLOBAL GlobalFree(HGLOBAL h) { std::free(h); return nullptr; }

// ---------------------------------------------------------------------------
// Time conversion
// ---------------------------------------------------------------------------
inline BOOL FileTimeToSystemTime(const FILETIME* ft, SYSTEMTIME* st) {
    if (!ft || !st) return FALSE;
    uint64_t ticks = ((uint64_t)ft->dwHighDateTime << 32) | ft->dwLowDateTime;
    if (ticks < svcompat::kUnixEpochTicks) return FALSE;
    time_t unixSec = (time_t)((ticks - svcompat::kUnixEpochTicks) / 10000000ULL);
    uint64_t rem100ns = (ticks - svcompat::kUnixEpochTicks) % 10000000ULL;
    struct tm tmv;
    gmtime_r(&unixSec, &tmv);
    st->wYear = (WORD)(tmv.tm_year + 1900);
    st->wMonth = (WORD)(tmv.tm_mon + 1);
    st->wDay = (WORD)tmv.tm_mday;
    st->wDayOfWeek = (WORD)tmv.tm_wday;
    st->wHour = (WORD)tmv.tm_hour;
    st->wMinute = (WORD)tmv.tm_min;
    st->wSecond = (WORD)tmv.tm_sec;
    st->wMilliseconds = (WORD)(rem100ns / 10000ULL);
    return TRUE;
}

// ---------------------------------------------------------------------------
// COM / GUID stubs
// ---------------------------------------------------------------------------
#define COINIT_APARTMENTTHREADED 0x2
#define COINIT_MULTITHREADED     0x0
#define CLSCTX_INPROC_SERVER     0x1

inline HRESULT CoInitializeEx(void*, DWORD) { return S_OK; }
inline void CoUninitialize() {}
inline HRESULT CoCreateGuid(GUID* g) {
    if (!g) return E_POINTER;
    // Random GUID (v4) from std::random_device-quality entropy via /dev/urandom
    // fallback to time+pid mix; uniqueness only matters for temp file names.
    FILE* f = std::fopen("/dev/urandom", "rb");
    if (f) { size_t n = std::fread(g, 1, sizeof(GUID), f); std::fclose(f); if (n == sizeof(GUID)) {
        g->Data3 = (uint16_t)((g->Data3 & 0x0FFF) | 0x4000);
        g->Data4[0] = (uint8_t)((g->Data4[0] & 0x3F) | 0x80);
        return S_OK;
    } }
    std::memset(g, 0, sizeof(GUID));
    g->Data1 = (uint32_t)GetTickCount64() ^ GetCurrentProcessId();
    g->Data2 = (uint16_t)GetCurrentThreadId();
    return S_OK;
}

struct IUnknown {
    virtual HRESULT QueryInterface(REFIID riid, void** ppv) = 0;
    virtual ULONG AddRef() = 0;
    virtual ULONG Release() = 0;
    virtual ~IUnknown() = default;
};

// IID_PPV_ARGS: the real macro expands to __uuidof(T), iid, void** — three
// arguments for CoCreateInstance-style calls. Mirror via the iid_of<T> trait.
// (Comma inside the template argument must be macro-protected.)
template <class T> const IID& iid_of();
#define SV_IID_OF_PP(pp) iid_of<std::remove_pointer_t<std::remove_pointer_t<decltype(pp)>>>()
#define IID_PPV_ARGS(pp) SV_IID_OF_PP(pp), reinterpret_cast<void**>(pp)

// CLSID_WICImagingFactory: defined in sv_wic.h (needs GUID value)
HRESULT CoCreateInstance(REFCLSID clsid, IUnknown* outer, DWORD ctx, REFIID iid, void** ppv);

// IStream (memory-backed; used by WIC stubs and SVG paths)
struct IStream : IUnknown {
    virtual HRESULT Read(void* buf, ULONG cb, ULONG* read) = 0;
    virtual HRESULT Write(const void* buf, ULONG cb, ULONG* written) = 0;
    virtual HRESULT Seek(LONGLONG move, DWORD origin, ULONGLONG* newPos) = 0;
    virtual HRESULT Stat(void* statstg, DWORD flags) = 0;
    virtual HRESULT Clone(IStream** out) = 0;
};
HRESULT CreateStreamOnHGlobal(HGLOBAL hMem, BOOL deleteOnRelease, IStream** out);
IStream* SHCreateMemStream(const BYTE* data, UINT size);

// ---------------------------------------------------------------------------
// Threads / threadpool
// ---------------------------------------------------------------------------
typedef unsigned (__stdcall *sv_thread_fn)(void*);
inline uintptr_t _beginthreadex(void* sa, unsigned stack, unsigned (*fn)(void*),
                                void* arg, unsigned flags, unsigned* tid) {
    (void)sa; (void)stack; (void)flags; (void)tid;
    auto* t = new std::thread([fn, arg]() { fn(arg); });
    t->detach();
    // Return a dummy non-zero handle; CloseHandle on it is a no-op.
    return (uintptr_t)t;
}

typedef void (*sv_tp_cb)(void* instance, void* arg);
struct sv_tp_instance {};
typedef sv_tp_instance* PTP_CALLBACK_INSTANCE;
inline BOOL TrySubmitThreadpoolCallback(void (*fn)(PTP_CALLBACK_INSTANCE, void*),
                                        void* arg, void* env) {
    (void)env;
    std::thread([fn, arg]() { fn(nullptr, arg); }).detach();
    return TRUE;
}

// ---------------------------------------------------------------------------
// Events (auto-reset semantics approximated with mutex+cv)
// ---------------------------------------------------------------------------
HANDLE CreateEventW(LPSECURITY_ATTRIBUTES sa, BOOL manualReset, BOOL initialState, LPCWSTR name);
BOOL SetEvent(HANDLE h);
BOOL ResetEvent(HANDLE h);
DWORD WaitForSingleObject(HANDLE h, DWORD ms);

// ---------------------------------------------------------------------------
// Messages (no-op until the SDL3 layer installs a sink)
// ---------------------------------------------------------------------------
inline BOOL PostMessageW(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
    extern BOOL sv_post_message(HWND, UINT, WPARAM, LPARAM);
    return sv_post_message(hwnd, msg, wp, lp);
}
#define PostMessage PostMessageW

// ---------------------------------------------------------------------------
// Misc
// ---------------------------------------------------------------------------
inline void ZeroMemory(void* p, size_t n) { std::memset(p, 0, n); }
inline void SecureZeroMemory(void* p, size_t n) { std::memset(p, 0, n); }
inline void CopyMemory(void* d, const void* s, size_t n) { std::memcpy(d, s, n); }
inline void MoveMemory(void* d, const void* s, size_t n) { std::memmove(d, s, n); }
inline void FillMemory(void* d, size_t n, BYTE v) { std::memset(d, v, n); }

inline HMODULE GetModuleHandleW(LPCWSTR) { return (HMODULE)(intptr_t)1; }
inline void* GetProcAddress(HMODULE, const char*) { return nullptr; }
inline HMODULE LoadLibraryW(LPCWSTR) { return nullptr; }
inline BOOL FreeLibrary(HMODULE) { return FALSE; }

inline BOOL GetProcessMemoryInfo(HANDLE, PROCESS_MEMORY_COUNTERS* pmc, DWORD cb) {
    if (!pmc || cb < sizeof(PROCESS_MEMORY_COUNTERS)) return FALSE;
    std::memset(pmc, 0, sizeof(*pmc));
    pmc->cb = sizeof(*pmc);
    FILE* f = std::fopen("/proc/self/statm", "r");
    if (f) {
        unsigned long size = 0, resident = 0;
        if (std::fscanf(f, "%lu %lu", &size, &resident) == 2) {
            long ps = sysconf(_SC_PAGESIZE);
            pmc->WorkingSetSize = (SIZE_T)resident * (SIZE_T)ps;
            pmc->PeakWorkingSetSize = pmc->WorkingSetSize;
            pmc->PagefileUsage = pmc->WorkingSetSize;
        }
        std::fclose(f);
    }
    return TRUE;
}

// Job objects: no POSIX equivalent needed for Phase 0 (worker subprocess path
// is disabled on Linux; see HeavyLanePool guard).
#define JOB_OBJECT_LIMIT_KILL_ON_JOB_CLOSE 0x2000
#define JobObjectExtendedLimitInformation 9
typedef struct _JOBOBJECT_BASIC_LIMIT_INFORMATION {
    LARGE_INTEGER PerProcessUserTimeLimit, PerJobUserTimeLimit;
    DWORD LimitFlags;
    SIZE_T MinimumWorkingSetSize, MaximumWorkingSetSize;
    DWORD ActiveProcessLimit;
    ULONG_PTR Affinity;
    DWORD PriorityClass, SchedulingClass;
} JOBOBJECT_BASIC_LIMIT_INFORMATION;
typedef struct _IO_COUNTERS { ULONGLONG a,b,c,d,e,f; } IO_COUNTERS;
typedef struct _JOBOBJECT_EXTENDED_LIMIT_INFORMATION {
    JOBOBJECT_BASIC_LIMIT_INFORMATION BasicLimitInformation;
    IO_COUNTERS IoInfo;
    SIZE_T ProcessMemoryLimit, JobMemoryLimit, PeakProcessMemoryUsed, PeakJobMemoryUsed;
} JOBOBJECT_EXTENDED_LIMIT_INFORMATION;
inline HANDLE CreateJobObjectW(LPSECURITY_ATTRIBUTES, LPCWSTR) { return (HANDLE)(intptr_t)2; }
inline BOOL SetInformationJobObject(HANDLE, int, const void*, DWORD) { return TRUE; }
inline BOOL AssignProcessToJobObject(HANDLE, HANDLE) { return TRUE; }
inline BOOL TerminateProcess(HANDLE, UINT) { return FALSE; }

typedef struct _STARTUPINFOW {
    DWORD cb; LPWSTR lpReserved, lpDesktop, lpTitle;
    DWORD dwX, dwY, dwXSize, dwYSize, dwXCountChars, dwYCountChars, dwFillAttribute, dwFlags;
    WORD wShowWindow, cbReserved2; BYTE* lpReserved2;
    HANDLE hStdInput, hStdOutput, hStdError;
} STARTUPINFOW;
typedef struct _PROCESS_INFORMATION {
    HANDLE hProcess, hThread; DWORD dwProcessId, dwThreadId;
} PROCESS_INFORMATION;
#define STARTF_FORCEOFFFEEDBACK 0x80
#define CREATE_NO_WINDOW 0x08000000
inline BOOL CreateProcessW(LPCWSTR, LPWSTR, LPSECURITY_ATTRIBUTES, LPSECURITY_ATTRIBUTES,
                           BOOL, DWORD, void*, LPCWSTR, STARTUPINFOW*, PROCESS_INFORMATION*) {
    SetLastError(ERROR_INVALID_FUNCTION);
    return FALSE; // Linux: subprocess decode worker disabled (Phase 0)
}

// GDI stubs (shell-thumbnail path only)
inline int GetObject(HANDLE, int, void*) { return 0; }
inline BOOL DeleteObject(HANDLE) { return FALSE; }

// Shell stubs
inline HRESULT SHCreateItemFromParsingName(LPCWSTR, void*, REFIID, void**) { return E_NOTIMPL; }

// ---------------------------------------------------------------------------
// PROPVARIANT (metadata reader stubs never fill these, but code must compile)
// ---------------------------------------------------------------------------
#define VT_EMPTY 0
#define VT_UI1 17
#define VT_UI2 18
#define VT_UI4 19
#define VT_I8 20
#define VT_UI8 21
#define VT_I4 3
#define VT_R8 5
#define VT_BSTR 8
#define VT_LPSTR 30
#define VT_LPWSTR 31
#define VT_VECTOR 0x1000

typedef struct tagPROPVARIANT {
    uint16_t vt;
    uint16_t wReserved1, wReserved2, wReserved3;
    union {
        ULARGE_INTEGER uhVal;
        LARGE_INTEGER hVal;
        LONG lVal;
        ULONG ulVal;
        USHORT uiVal;
        double dblVal;
        LPWSTR pwszVal;
        LPSTR pszVal;
        LPWSTR bstrVal;
        struct { ULONG cElems; BYTE* pElems; } caub;
        struct { ULONG cElems; ULARGE_INTEGER* pElems; } cauh;
        BYTE bVal;
    };
} PROPVARIANT;

inline void PropVariantInit(PROPVARIANT* p) { std::memset(p, 0, sizeof(*p)); }
inline HRESULT PropVariantClear(PROPVARIANT* p) { std::memset(p, 0, sizeof(*p)); return S_OK; }
inline HRESULT PropVariantToString(const PROPVARIANT& p, wchar_t* buf, UINT chars) {
    if (p.vt == VT_LPWSTR && p.pwszVal) {
        size_t n = std::wcslen(p.pwszVal);
        if (n >= chars) return E_INVALIDARG;
        std::wmemcpy(buf, p.pwszVal, n + 1);
        return S_OK;
    }
    if (chars) buf[0] = 0;
    return S_OK;
}
inline HRESULT PropVariantToDouble(const PROPVARIANT& p, double* out) {
    if (p.vt == VT_R8) { *out = p.dblVal; return S_OK; }
    if (p.vt == VT_I4) { *out = (double)p.lVal; return S_OK; }
    if (p.vt == VT_UI8) { *out = (double)p.uhVal.QuadPart; return S_OK; }
    if (p.vt == VT_I8) { *out = (double)p.hVal.QuadPart; return S_OK; }
    return E_INVALIDARG;
}

// ---------------------------------------------------------------------------
// DXGI / D2D geometry types used by core headers (values only, no rendering)
// ---------------------------------------------------------------------------
typedef enum DXGI_COLOR_SPACE_TYPE {
    DXGI_COLOR_SPACE_RGB_FULL_G22_NONE_P709 = 0,
    DXGI_COLOR_SPACE_RGB_FULL_G2084_NONE_P2020 = 10,
    DXGI_COLOR_SPACE_RGB_STUDIO_G2084_NONE_P2020 = 11,
    DXGI_COLOR_SPACE_RGB_FULL_G22_NONE_P2020 = 12,
} DXGI_COLOR_SPACE_TYPE;

typedef enum DXGI_FORMAT {
    DXGI_FORMAT_UNKNOWN = 0,
    DXGI_FORMAT_B8G8R8A8_UNORM = 87,
} DXGI_FORMAT;

struct D2D1_SIZE_F { float width, height; };
struct D2D1_POINT_2F { float x, y; };
struct D2D1_RECT_F { float left, top, right, bottom; };
struct D2D1_COLOR_F { float r, g, b, a; };
struct D2D1_MATRIX_3X2_F { float _11,_12,_21,_22,_31,_32; };

// GPU bitmap handle placeholder (TileState::bitmap). Phase 3 replaces the
// D2D texture cache with SDL_GPU textures; the core only stores/compares it.
struct ID2D1Bitmap1 : IUnknown {
    HRESULT QueryInterface(REFIID, void** ppv) override { if (ppv) *ppv = nullptr; return E_NOINTERFACE; }
    ULONG AddRef() override { return ++ref_; }
    ULONG Release() override { ULONG r = --ref_; if (r == 0) delete this; return r; }
    std::atomic<ULONG> ref_{1};
};

// D2D1:: helper namespace (geometry constructors used in guarded-out code)
namespace D2D1 {
inline D2D1_SIZE_F SizeF(float w, float h) { return {w, h}; }
inline D2D1_POINT_2F Point2F(float x, float y) { return {x, y}; }
inline D2D1_COLOR_F ColorF(float r, float g, float b, float a = 1.f) { return {r,g,b,a}; }
}

// ---------------------------------------------------------------------------
// DirectX PackedVector: float -> half conversion (IEEE 754 binary16)
// ---------------------------------------------------------------------------
namespace DirectX { namespace PackedVector {
inline uint16_t XMConvertFloatToHalf(float value) {
    uint32_t bits;
    std::memcpy(&bits, &value, 4);
    uint32_t sign = (bits >> 16) & 0x8000;
    int32_t exp = (int32_t)((bits >> 23) & 0xFF) - 127 + 15;
    uint32_t mant = bits & 0x7FFFFF;
    if (((bits >> 23) & 0xFF) == 0xFF) {           // Inf / NaN
        return (uint16_t)(sign | 0x7C00 | (mant ? 0x200 : 0));
    }
    if (exp >= 0x1F) return (uint16_t)(sign | 0x7C00); // overflow -> Inf
    if (exp <= 0) {
        if (exp < -10) return (uint16_t)sign;
        mant |= 0x800000;
        uint32_t shift = (uint32_t)(14 - exp);
        uint32_t sub = mant >> shift;
        // round to nearest even
        uint32_t rem = mant & ((1u << shift) - 1);
        uint32_t half = 1u << (shift - 1);
        if (rem > half || (rem == half && (sub & 1))) sub++;
        return (uint16_t)(sign | sub);
    }
    uint32_t h = (uint32_t)(exp << 10) | (mant >> 13);
    uint32_t rem = mant & 0x1FFF;
    if (rem > 0x1000 || (rem == 0x1000 && (h & 1))) h++;
    return (uint16_t)(sign | h);
}
inline float XMConvertHalfToFloat(uint16_t value) {
    uint32_t sign = (uint32_t)(value & 0x8000) << 16;
    uint32_t exp = (value >> 10) & 0x1F;
    uint32_t mant = value & 0x3FF;
    uint32_t bits;
    if (exp == 0) {
        if (mant == 0) { bits = sign; }
        else {
            // subnormal half -> normalized float
            exp = 127 - 15 + 1;
            while (!(mant & 0x400)) { mant <<= 1; --exp; }
            mant &= 0x3FF;
            bits = sign | (exp << 23) | (mant << 13);
        }
    } else if (exp == 0x1F) {
        bits = sign | 0x7F800000 | (mant << 13);
    } else {
        bits = sign | ((exp - 15 + 127) << 23) | (mant << 13);
    }
    float f;
    std::memcpy(&f, &bits, 4);
    return f;
}
}} // namespace DirectX::PackedVector

#endif // SV_COMPAT_H