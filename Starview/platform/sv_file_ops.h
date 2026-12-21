// ============================================================================
// sv_file_ops.h — Phase 1: file operations (replaces SHFileOperation recycle
// bin + Explorer reveal on Windows).
// ============================================================================
#pragma once
#include <string>

namespace svfileops {

// Move a file/directory to the freedesktop trash. On success the item is
// recoverable from the desktop trash UI. `error` receives a human-readable
// reason on failure.
bool MoveToTrash(const std::wstring& path, std::wstring* error = nullptr);

// Show the item in the desktop file manager (open its parent folder).
bool RevealInFileManager(const std::wstring& path);

// Natural ("explorer-like") sort: file2 < file10, case-insensitive.
int NaturalCompare(const std::wstring& a, const std::wstring& b);

} // namespace svfileops
