// ============================================================================
// ui_overlay.h — Phase 3: overlay UI (info bar, window controls, settings)
// ----------------------------------------------------------------------------
// Everything here is drawn on a svui::Canvas in window pixels and uploaded by
// the presenter as a straight-alpha texture. Hit-testing works in the same
// coordinate space; the app loop calls Hit() on mouse events and acts on the id.
// ============================================================================
#pragma once
#include "ui_canvas.h"

#include <string>
#include <utility>
#include <vector>

namespace svui {

enum class Hit {
    None,
    WindowMinimize,
    WindowMaximize,
    WindowClose,
    ControlBar,     // the top-right control pill's background (drag handle)
    InfoBar,
    ExifPanel,      // the persistent EXIF info panel (top-left)
    SettingsBackdrop,
    SettingsClose,
    SettingsHelp,
    HelpClose,
    AboutClose,
    SettingsTabVisual,
    SettingsTabBehaviour,
    RowTheme,
    RowInfoBar,
    RowFontDec,
    RowFontInc,
    RowGpuPrev,
    RowGpuNext,
    RowResizeOnBrowse,
    RowMaximizeFullscreen,
    RowInfoCornerPrev,
    RowInfoCornerNext,
    RowZoomBelow100,
    RowAllowMultiInstance,
    RowAlwaysOnTop,
    RowPrefetchNeighbors,
    RowAbout,
    // about dialog
    AboutOk,
    // first-run welcome dialog
    FirstRunSetDefault,
    FirstRunSkip,
    // settings: set as default image viewer
    RowSetDefaultViewer,
    // click/tap hot zones at the left/right edges to step through siblings
    NavPrev,
    NavNext,
    // playback controls (animations)
    PlayPause,
    PrevFrame,
    NextFrame,
    SeekBar,
    // rename box
    RenameField,
    RenameOk,
    RenameCancel,
    // context menu
    MenuOpen,
    MenuCopyPath,
    MenuReveal,
    MenuRename,
    MenuDelete,
    MenuExif,
    MenuSettings,
    MenuExit,
};

// Top-right control pill geometry in UI units (multiplied by the window's
// pixel scale by the overlay; the in-window hit test uses the same numbers in
// window points).
struct ControlPill {
    static constexpr float kBtnW = 34.0f, kBtnH = 26.0f, kPad = 6.0f, kGap = 2.0f;
    static constexpr float kMargin = 12.0f;
    static constexpr float kW = kBtnW * 3 + kGap * 2 + kPad * 2;
    static constexpr float kH = kBtnH + kPad * 2;
};

struct GpuOption {
    std::string value; // "auto" | "integrated" | "discrete" | "amd" | "intel" | "nvidia"
    std::string label; // e.g. "AMD Radeon 780M  (integrated)"
};

struct Settings {
    bool settingsOpen = false; // settings modal visible
    bool helpOpen = false;     // keyboard shortcuts page (from settings "?")
    bool aboutOpen = false;    // about dialog
    bool exifOpen = false;     // EXIF info dialog (context menu)
    // EXIF key/value rows for the dialog, filled when it is opened
    std::vector<std::pair<std::string, std::string>> exifRows;
    bool firstRun = false;     // first-run welcome dialog (offered once)
    std::string defaultViewerResult; // transient status line (settings row)
    bool showPlaybackControls = true;
    int tab = 0;              // 0 visual, 1 behaviour
    bool lightTheme = false;
    bool showInfoBar = true;
    int infoBarFontPt = 12;
    int infoBarCorner = 0;            // 0=bottom-left 1=bottom-right 2=top-left 3=top-right 4=below the image
    bool resizeWindowOnBrowse = false; // fit window to each new image
    bool maximizeIsFullscreen = false; // maximize button -> fullscreen
    bool allowZoomBelow100 = false;    // allow zooming out below 100% (default: no)
    bool allowMultipleInstances = false; // run several windows instead of handing off
    bool alwaysOnTop = false;  // keep the window above other windows
    bool prefetchNeighbors = true; // decode the ±2 siblings in the background
    std::string gpuPreference = "auto";
    int gpuIndex = 0;            // index into gpuOptions
    std::vector<GpuOption> gpuOptions; // filled once at startup
    std::string version = "1.0.0";
    std::string author = "Hameln";
    std::string email = "light.elf.vn@gmail.com";
};

struct OverlayInfo {
    std::string fileName;
    std::string position;   // "2 / 3"
    std::string dimensions; // "1920 × 1200"
    std::string fileSize;   // "23.6 KB"
    std::string zoom;       // "67%"
    // progressive loading (large decodes)
    bool loading = false;
    float loadProgress = 0.0f; // 0..1
    // animation
    bool animated = false;
    bool playing = false;
    uint32_t frameIndex = 0;
    uint32_t totalFrames = 0;
    // rename box
    bool renaming = false;
    std::string renameText;
    std::string renameHint; // error text (empty = none)
    int renameCursor = 0;   // caret position in bytes
    // sibling navigation availability (prev/next edge zones shown only when
    // more than one image is in the folder)
    bool canNavigate = false;
    // context menu
    bool menuOpen = false;
    float menuX = 0, menuY = 0; // requested popup position (window px)
    bool hasImage = true;       // false on the blank (no file) state
    // A/B gain-map split (toggled with H)
    bool gainMapSplit = false;
};

class Overlay {
public:
    // Window pixel size + UI scale (wm scale, e.g. 1.0 / 1.5 / 2.0).
    void Resize(int w, int h, float scale);
    void SetDirty() { dirty_ = true; }
    void SetMouse(float x, float y); // updates hover state, marks dirty on change

    bool showControls = true; // hide window control pill (fullscreen w/ pointer away)

    // Fullscreen chrome state (driven by main_linux.cpp):
    //  - fullscreen: the info bar and the control pill are hidden until the
    //    pointer hovers over them (chromeRevealed);
    //  - maximized: the pill's middle button shows a restore glyph.
    bool fullscreen = false;
    bool chromeRevealed = true;
    bool maximized = false;

    // True when the canvas-space point (x, y) is over the info bar's or the
    // control pill's area. In fullscreen this is what reveals the chrome.
    bool MouseInChromeZone(float x, float y) const;

    // Corner name for the info bar setting (for display in settings).
    static const char* CornerName(int corner); // 0..4 (4 = below the image)
    static constexpr int kInfoBarPositions = 5;

    // Draw the overlay for the given state. Returns true if the canvas changed.
    bool Render(const OverlayInfo& info, const Settings& st, float windowW, float windowH);
    bool Dirty() const { return dirty_; }
    void ClearDirty() { dirty_ = false; }
    const uint8_t* Pixels() const { return canvas_.Pixels(); }
    int Width() const { return canvas_.Width(); }
    int Height() const { return canvas_.Height(); }

    Hit Test(float x, float y) const; // hit at window pixel coords
    // Centre of the first interactive row matching `h` (used by the self-test
    // harness to drive real clicks through the SDL event queue).
    bool HitCenter(Hit h, float* cx, float* cy) const;
    bool RectOf(Hit h, float* x, float* y, float* w, float* hh) const;

private:
    struct Row {
        Hit hit;
        float x, y, w, h;
    };
    void AddRow(Hit hit, float x, float y, float w, float hh) {
        rows_.push_back({hit, x, y, w, hh});
    }
    void DrawWindowControls(Canvas& c, const OverlayInfo& info, const Settings& st);
    void DrawInfoBar(Canvas& c, const OverlayInfo& info, const Settings& st);
    // Info bar geometry in canvas pixels (computed whether or not it is drawn,
    // so the fullscreen chrome hover zone works while the bar is hidden).
    void MeasureInfoBar(Canvas& c, const OverlayInfo& info, const Settings& st);
    float infoBarX_ = 0, infoBarY_ = 0, infoBarW_ = 0, infoBarH_ = 0;
    void DrawSettings(Canvas& c, const Settings& st, int w, int h);
    void DrawPlayback(Canvas& c, const OverlayInfo& info, const Settings& st,
                      float cx, float y);
    void DrawRename(Canvas& c, const OverlayInfo& info, const Settings& st);
    void DrawMenu(Canvas& c, const OverlayInfo& info, const Settings& st);
    void DrawExif(Canvas& c, const Settings& st);
    void DrawHelp(Canvas& c, const Settings& st);
    void DrawAbout(Canvas& c, const Settings& st);
    void DrawFirstRun(Canvas& c, const Settings& st);
    void DrawNavZones(Canvas& c, const Settings& st, bool hoverPrev, bool hoverNext);
    float infoBarTop_ = 0;
    float infoBarBottom_ = 0;

    Canvas canvas_;
    int w_ = 0, h_ = 0;
    float scale_ = 1.0f;
    bool dirty_ = true;
    float mouseX_ = -1, mouseY_ = -1;
    Hit hover_ = Hit::None;
    std::vector<Row> rows_;
};

} // namespace svui
