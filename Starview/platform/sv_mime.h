// ============================================================================
// sv_mime.h — Phase 7: default image viewer associations (xdg-mime)
// ----------------------------------------------------------------------------
// Makes Starview the default handler for every supported image type by
// writing the freedesktop "Default Applications" section of
// $XDG_CONFIG_HOME/mimeapps.list. The desktop id is resolved from the
// installed .desktop file (starview.desktop), and each MIME type is only
// written when the .desktop's MimeType= list includes it (or when it is one
// of the common image types we ship for).
// ============================================================================
#pragma once
#include <string>
#include <vector>

namespace svmime {

// MIME types Starview handles (mirrors packaging/starview.desktop).
const std::vector<std::string>& SupportedMimeTypes();

// True when the association has already been applied (first run done).
bool AssociationsApplied();

// Mark the first-run association as offered (a key in the Starview.ini).
void MarkAssociationsApplied();

// True when the installed .desktop file is present (i.e. this is not a
// portable/test copy). The first-run dialog only offers to set the default
// when that file actually exists.
bool DesktopFileInstalled();

// Set Starview as the default handler for all supported MIME types.
// Returns the number of MIME types written, or -1 when no .desktop file was
// found (not an installed package). `error` receives a reason on failure.
int SetAsDefaultViewer(std::string* error = nullptr);

// Test hook: override the resolved desktop id (empty = auto-detect from
// /usr/share/applications/starview.desktop or $XDG_DATA_HOME).
void SetDesktopIdOverride(const std::string& id);

} // namespace svmime
