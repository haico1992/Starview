// ============================================================================
// sv_platform_linux.cpp — definitions the core references that live in
// main.cpp on Windows (globals, config stubs) + DisplayColorInfo Linux impl.
// Phase 0: headless defaults; Phase 1 replaces config with XDG INI settings.
// ============================================================================
#include "pch.h"
#include "EditState.h"
#include "DisplayColorInfo.h"
#include "ImageLoader.h"
#include "AppContext.h"
#include <cmath>

// --- Globals defined in main.cpp on Windows -------------------------------
RuntimeConfig g_runtime;
float g_uiScale = 1.0f;
HWND g_mainHwnd = nullptr;
std::unique_ptr<CImageLoader> g_imageLoader;
// g_uiRenderer is declared in AppContext.h but only used by UI code; the core
// references it via RequestRepaint, which is a no-op headless. A complete type
// is required for unique_ptr's destructor instantiation.
class UIRenderer {};
std::unique_ptr<UIRenderer> g_uiRenderer;

void RequestRepaint(Starview::PaintLayer) {
    // Headless: nothing to repaint. Phase 2 wires this to the SDL event loop.
}

// --- Config path stubs (Phase 1: XDG INI) ----------------------------------
std::wstring GetConfigPath() {
    const char* xdg = getenv("XDG_CONFIG_HOME");
    std::string base = xdg ? xdg : (std::string(getenv("HOME") ? getenv("HOME") : ".") + "/.config");
    return svcompat::FromPath(base + "/Starview/Starview.ini");
}
void SaveConfig() {}
void LoadConfig() {}

// --- MP4 animator: Media Foundation is Windows-only; Phase 5 adds FFmpeg ----
#include "AnimationDecoder.h"
namespace Starview {
std::unique_ptr<IAnimationDecoder> CreateMp4Animator() { return nullptr; }
}

// --- DisplayColorInfo: Linux stub (Phase 4 replaces with Wayland HDR) ------
// The core only calls these via ImageEngine/CompositionEngine paths that are
// not exercised headless; provide no-op implementations so the archive links.
namespace Starview {
bool DisplayColorInfo::Refresh(HWND, bool) { return false; }
bool DisplayColorInfo::QueryMonitorState(HMONITOR, DisplayColorState* out) {
    if (out) *out = DisplayColorState{};
    return false;
}
void DisplayColorInfo::InvalidateHardwareCache() {}
bool DisplayColorInfo::QueryForMonitor(HMONITOR, DisplayColorState*) { return false; }
float DisplayColorInfo::QuerySdrWhiteLevelNits(const std::wstring&) const { return 80.0f; }

float DisplayColorState::GetEffectivePeakNits(float peakNitsOverride) const {
    if (peakNitsOverride > 0.0f) return peakNitsOverride;
    return maxLuminanceNits > 0.0f ? maxLuminanceNits : 80.0f;
}
float DisplayColorState::GetHdrHeadroomStops(float peakNitsOverride) const {
    const float peak = GetEffectivePeakNits(peakNitsOverride);
    const float white = sdrWhiteLevelNits > 0.0f ? sdrWhiteLevelNits : 80.0f;
    if (peak <= white) return 0.0f;
    return std::log2(peak / white);
}

const wchar_t* ToString(TransferFunction value) {
    switch (value) {
        case TransferFunction::SRGB: return L"sRGB";
        case TransferFunction::Linear: return L"Linear";
        case TransferFunction::PQ: return L"PQ";
        case TransferFunction::HLG: return L"HLG";
        case TransferFunction::Gamma22: return L"Gamma 2.2";
        case TransferFunction::Gamma28: return L"Gamma 2.8";
        case TransferFunction::Rec709: return L"Rec.709";
        default: return L"Unknown";
    }
}
const wchar_t* ToString(ColorPrimaries value) {
    switch (value) {
        case ColorPrimaries::SRGB: return L"sRGB";
        case ColorPrimaries::DisplayP3: return L"Display P3";
        case ColorPrimaries::Rec2020: return L"Rec.2020";
        case ColorPrimaries::AdobeRGB: return L"Adobe RGB";
        case ColorPrimaries::ProPhotoRGB: return L"ProPhoto RGB";
        case ColorPrimaries::ACES: return L"ACES";
        default: return L"Unknown";
    }
}
} // namespace Starview