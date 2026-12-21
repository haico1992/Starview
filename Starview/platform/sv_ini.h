// ============================================================================
// sv_ini.h — Phase 1 platform shims: XDG paths + Win32-compatible INI access
// ----------------------------------------------------------------------------
// The Windows build uses GetPrivateProfileStringW / WritePrivateProfileStringW
// against a single Starview.ini. These replacements keep the exact Win32
// call shapes (so existing call sites compile unchanged) but resolve the file
// through XDG base directories and parse UTF-8 INI on disk.
// ============================================================================
#pragma once
#include <string>

namespace svini {

// --- XDG base directories (freedesktop spec, with sensible fallbacks) ------
std::string ConfigDir();  // $XDG_CONFIG_HOME/Starview
std::string DataDir();    // $XDG_DATA_HOME/Starview
std::string CacheDir();   // $XDG_CACHE_HOME/Starview
std::string RuntimeDir(); // $XDG_RUNTIME_DIR (fallback /tmp/starview-<uid>)
std::string IniPath();    // ConfigDir()/Starview.ini

// Create a directory (and parents). Returns true if it exists afterwards.
bool EnsureDir(const std::string& dir);

// --- Win32-compatible INI APIs (wide strings, UTF-8 file on disk) -----------
// filePath empty  -> IniPath()
// filePath L"xxx" -> relative name under ConfigDir()
// Section/key matching is case-insensitive, like the Win32 implementation.
unsigned int GetString(const std::wstring& section, const std::wstring& key,
                       const std::wstring& def, std::wstring& out,
                       const std::wstring& filePath = L"");
unsigned int GetInt(const std::wstring& section, const std::wstring& key,
                    int def, const std::wstring& filePath = L"");
bool Write(const std::wstring& section, const std::wstring& key,
           const std::wstring& value, const std::wstring& filePath = L"");
bool DeleteKey(const std::wstring& section, const std::wstring& key,
               const std::wstring& filePath = L"");

} // namespace svini
