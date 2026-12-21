// ============================================================================
// ui_dump.cpp — headless overlay snapshot: renders each UI state to a PPM
// ----------------------------------------------------------------------------
// Usage: sv-ui-dump <outdir>   (writes info-floating.ppm, info-docked.ppm,
//        settings-visual.ppm, settings-behaviour.ppm, light.ppm, hover.ppm)
// ============================================================================
#include "ui_overlay.h"

#include <cstdio>
#include <string>
#include <vector>

namespace {

void WritePpmRgba(const std::string& path, int w, int h, const uint8_t* rgba) {
    FILE* f = std::fopen(path.c_str(), "wb");
    if (!f) return;
    std::fprintf(f, "P7\nWIDTH %d\nHEIGHT %d\nDEPTH 4\nMAXVAL 255\nTUPLTYPE RGB_ALPHA\nENDHDR\n", w, h);
    std::fwrite(rgba, 1, static_cast<size_t>(w) * h * 4, f);
    std::fclose(f);
    std::printf("wrote %s\n", path.c_str());
}

svui::Settings MakeSettings() {
    svui::Settings st;
    st.resizeWindowOnBrowse = false;
    st.maximizeIsFullscreen = false;
    st.version = "1.0.0";
    st.gpuOptions = {
        {"auto", "auto (integrated preferred)"},
        {"amd", "AMD  (integrated)"},
        {"nvidia", "NVIDIA  (discrete)"},
    };
    return st;
}

svui::OverlayInfo MakeInfo() {
    svui::OverlayInfo info;
    info.fileName = "DSC_3556.jxl";
    info.position = "3 / 12";
    info.dimensions = "8192 \xC3\x97 5464";
    info.fileSize = "24.6 MB";
    info.zoom = "67%";
    return info;
}

} // namespace

int main(int argc, char** argv) {
    const std::string out = argc > 1 ? argv[1] : ".";
    const int W = 1280, H = 800;
    svui::Overlay ov;
    ov.Resize(W, H, 1.0f);
    svui::Settings st = MakeSettings();
    const svui::OverlayInfo info = MakeInfo();

    auto dump = [&](const std::string& name, svui::Settings s, float mx, float my) {
        ov.SetDirty();
        ov.SetMouse(mx, my);
        ov.Render(info, s, 0, 0);
        WritePpmRgba(out + "/" + name + ".ppm", ov.Width(), ov.Height(), ov.Pixels());
    };

    dump("info-floating", st, -1, -1);

    // edge navigation zones: visible hit targets + hover chevron
    {
        svui::OverlayInfo navInfo = info;
        navInfo.canNavigate = true;
        ov.Resize(W, H, 1.0f);
        ov.SetDirty();
        ov.SetMouse(-1, -1);
        ov.Render(navInfo, st, 0, 0);
        const float edgeX = 24, midY = H * 0.5f;
        if (ov.Test(edgeX, midY) != svui::Hit::NavPrev ||
            ov.Test(W - edgeX, midY) != svui::Hit::NavNext ||
            ov.Test(640, 400) != svui::Hit::None) {
            std::fprintf(stderr, "FAIL: nav zone hit targets wrong\n");
            return 1;
        }
        ov.SetDirty();
        ov.SetMouse(edgeX, midY);
        ov.Render(navInfo, st, 0, 0);
        WritePpmRgba(out + "/nav-hover-prev.ppm", ov.Width(), ov.Height(), ov.Pixels());
        ov.SetDirty();
        ov.SetMouse(W - edgeX, midY);
        ov.Render(navInfo, st, 0, 0);
        WritePpmRgba(out + "/nav-hover-next.ppm", ov.Width(), ov.Height(), ov.Pixels());
    }

    svui::Settings docked = st;
    docked.infoBarCorner = 4; // "Below the image"
    dump("info-docked", docked, -1, -1);

    svui::Settings settings = st;
    settings.settingsOpen = true;
    settings.tab = 0;
    dump("settings-visual", settings, -1, -1);

    settings.tab = 1;
    dump("settings-behaviour", settings, -1, -1);

    svui::Settings light = st;
    light.lightTheme = true;
    dump("light", light, -1, -1);

    // animation playback controls + info bar
    svui::Settings animSt = st;
    svui::OverlayInfo animInfo = info;
    animInfo.animated = true;
    animInfo.playing = true;
    animInfo.frameIndex = 12;
    animInfo.totalFrames = 48;
    ov.Resize(W, H, 1.0f);
    ov.SetDirty();
    ov.SetMouse(-1, -1);
    ov.Render(animInfo, animSt, 0, 0);
    WritePpmRgba(out + "/anim-controls.ppm", ov.Width(), ov.Height(), ov.Pixels());

    // rename box
    svui::OverlayInfo renInfo = info;
    renInfo.renaming = true;
    renInfo.renameText = "DSC_3556.jxl";
    renInfo.renameCursor = 9;
    ov.Resize(W, H, 1.0f);
    ov.SetDirty();
    ov.SetMouse(-1, -1);
    ov.Render(renInfo, animSt, 0, 0);
    WritePpmRgba(out + "/rename.ppm", ov.Width(), ov.Height(), ov.Pixels());

    // rename box with an error hint
    svui::OverlayInfo renErr = renInfo;
    renErr.renameHint = "A file with that name already exists";
    ov.Resize(W, H, 1.0f);
    ov.SetDirty();
    ov.SetMouse(-1, -1);
    ov.Render(renErr, animSt, 0, 0);
    WritePpmRgba(out + "/rename-error.ppm", ov.Width(), ov.Height(), ov.Pixels());

    // context menu
    svui::OverlayInfo menuInfo = info;
    menuInfo.menuOpen = true;
    menuInfo.menuX = 420;
    menuInfo.menuY = 300;
    ov.Resize(W, H, 1.0f);
    ov.SetDirty();
    ov.SetMouse(-1, -1);
    ov.Render(menuInfo, animSt, 0, 0);
    WritePpmRgba(out + "/menu.ppm", ov.Width(), ov.Height(), ov.Pixels());

    // keyboard shortcuts page
    svui::Settings helpSt = st;
    helpSt.settingsOpen = true;
    helpSt.helpOpen = true;
    ov.Resize(W, H, 1.0f);
    ov.SetDirty();
    ov.SetMouse(-1, -1);
    ov.Render(info, helpSt, 0, 0);
    WritePpmRgba(out + "/help.ppm", ov.Width(), ov.Height(), ov.Pixels());

    // first-run welcome dialog (offered once on first launch)
    {
        svui::Settings firstRunSt = st;
        firstRunSt.firstRun = true;
        ov.Resize(W, H, 1.0f);
        ov.SetDirty();
        ov.SetMouse(-1, -1);
        ov.Render(info, firstRunSt, 0, 0);
        WritePpmRgba(out + "/firstrun.ppm", ov.Width(), ov.Height(), ov.Pixels());
        float cx = 0, cy = 0;
        if (!ov.HitCenter(svui::Hit::FirstRunSetDefault, &cx, &cy) ||
            ov.Test(cx, cy) != svui::Hit::FirstRunSetDefault ||
            !ov.HitCenter(svui::Hit::FirstRunSkip, &cx, &cy) ||
            ov.Test(cx, cy) != svui::Hit::FirstRunSkip) {
            std::fprintf(stderr, "FAIL: first-run dialog hit targets missing\n");
            return 1;
        }
    }

    // about dialog (opened from Settings > About)
    svui::Settings aboutSt = st;
    aboutSt.settingsOpen = true;
    aboutSt.aboutOpen = true;
    aboutSt.version = "1.0.0";
    ov.Resize(W, H, 1.0f);
    ov.SetDirty();
    ov.SetMouse(-1, -1);
    ov.Render(info, aboutSt, 0, 0);
    WritePpmRgba(out + "/about.ppm", ov.Width(), ov.Height(), ov.Pixels());

    // context menu on the blank (no image) state
    svui::OverlayInfo blankInfo = info;
    blankInfo.fileName = "Starview";
    blankInfo.position = "Open an image: Ctrl+O  ·  drop a file here";
    blankInfo.hasImage = false;
    blankInfo.menuOpen = true;
    blankInfo.menuX = 420;
    blankInfo.menuY = 300;
    ov.Resize(W, H, 1.0f);
    ov.SetDirty();
    ov.SetMouse(-1, -1);
    ov.Render(blankInfo, animSt, 0, 0);
    WritePpmRgba(out + "/menu-blank.ppm", ov.Width(), ov.Height(), ov.Pixels());

    // hover state over the settings button (maximize) and while modal is open
    svui::Settings setHover = st;
    setHover.settingsOpen = true;
    setHover.tab = 0;
    ov.SetDirty();
    ov.Resize(W, H, 1.0f);
    // settings panel is centred; hover theme row
    ov.SetMouse(640, 300);
    ov.Render(info, setHover, 0, 0);
    WritePpmRgba(out + "/settings-hover.ppm", ov.Width(), ov.Height(), ov.Pixels());

    return 0;
}
