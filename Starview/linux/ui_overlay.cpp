// ============================================================================
// ui_overlay.cpp — overlay UI drawing + hit testing
// ============================================================================
#include "ui_overlay.h"

#include <algorithm>
#include <cmath>
#include <cstdio>

namespace svui {

namespace {

// --- palettes ---------------------------------------------------------------
struct Palette {
    Color panelBg, panelBorder, text, textDim, controlBg, controlBorder,
          accent, onAccent, hover, dim, shadow, pillBg, pillBorder, pillIcon;
};

Palette MakePalette(bool light) {
    Palette p;
    if (light) {
        p.panelBg = Rgb(0xF7F7F9, 250);
        p.panelBorder = Rgb(0x000000, 28);
        p.text = Rgb(0x1A1A1E);
        p.textDim = Rgb(0x6A6A72);
        p.controlBg = Rgb(0xFFFFFF, 255);
        p.controlBorder = Rgb(0x000000, 38);
        p.accent = Rgb(0x007AFF);
        p.onAccent = Rgb(0xFFFFFF);
        p.hover = Rgb(0x000000, 16);
        p.dim = Rgb(0x000000, 70);
        p.shadow = Rgb(0x000000, 60);
        p.pillBg = Rgb(0xFFFFFF, 225);
        p.pillBorder = Rgb(0x000000, 32);
        p.pillIcon = Rgb(0x1A1A1E);
    } else {
        p.panelBg = Rgb(0x1C1C20, 244);
        p.panelBorder = Rgb(0xFFFFFF, 26);
        p.text = Rgb(0xF2F2F5);
        p.textDim = Rgb(0x9A9AA4);
        p.controlBg = Rgb(0x2A2A30, 255);
        p.controlBorder = Rgb(0xFFFFFF, 34);
        p.accent = Rgb(0x0A84FF);
        p.onAccent = Rgb(0xFFFFFF);
        p.hover = Rgb(0xFFFFFF, 18);
        p.dim = Rgb(0xFFFFFF, 60);
        p.shadow = Rgb(0x000000, 150);
        p.pillBg = Rgb(0x141418, 225);
        p.pillBorder = Rgb(0xFFFFFF, 30);
        p.pillIcon = Rgb(0xF2F2F5);
    }
    return p;
}

bool InRect(float x, float y, float rx, float ry, float rw, float rh) {
    return x >= rx && y >= ry && x < rx + rw && y < ry + rh;
}

} // namespace

void Overlay::Resize(int w, int h, float scale) {
    w_ = w;
    h_ = h;
    scale_ = scale > 0.1f ? scale : 1.0f;
    canvas_.Resize(w, h);
    dirty_ = true;
}

void Overlay::SetMouse(float x, float y) {
    mouseX_ = x;
    mouseY_ = y;
    const Hit h = Test(x, y);
    if (h != hover_) {
        hover_ = h;
        dirty_ = true;
    }
}

// ============================================================================
// Window controls: a compact pill in the top-right corner.
//   ⋯ background = drag handle (Hit::ControlBar), buttons = min / max / close.
// Shown when the window is not fullscreen (or in fullscreen while the chrome
// is revealed: pointer moved / screen tapped).
// ============================================================================
void Overlay::DrawWindowControls(Canvas& c, const OverlayInfo& info, const Settings& st) {
    const float s = scale_;
    const float bw = 34 * s, bh = 26 * s;
    const float pad = 6 * s;
    const float gap = 2 * s;
    const float pillW = bw * 3 + gap * 2 + pad * 2, pillH = bh + pad * 2;
    const float px = w_ - pillW - 12 * s, py = 12 * s;
    // Light theme -> light glass pill with dark glyphs; dark theme -> dark.
    const Palette pal = MakePalette(st.lightTheme);
    c.FillRoundRect(px + 1 * s, py + 2 * s, pillW, pillH, pillH * 0.5f, WithAlpha(pal.shadow, 45));
    c.FillRoundRect(px, py, pillW, pillH, pillH * 0.5f, pal.pillBg);
    c.StrokeRoundRect(px, py, pillW, pillH, pillH * 0.5f, 1.0f, pal.pillBorder);

    auto btn = [&](int idx, Hit hit, int icon) {
        const float bx = px + pad + idx * (bw + gap), by = py + pad;
        const float cx = bx + bw * 0.5f, cy = by + bh * 0.5f;
        const bool hov = hover_ == hit;
        Color fg = pal.pillIcon;
        if (hov) {
            Color hi = (hit == Hit::WindowClose) ? Rgb(0xE5484D) : pal.hover;
            c.FillRoundRect(bx, by, bw, bh, bh * 0.45f, hi);
            if (hit == Hit::WindowClose) fg = Rgb(0xFFFFFF);
        }
        const float sz = 4.5f * s;
        if (icon == 0) { // minimize
            c.Line(cx - sz, cy + sz * 0.4f, cx + sz, cy + sz * 0.4f, 1.4f * s, fg);
        } else if (icon == 1 && maximized) { // restore: two offset squares
            c.StrokeRoundRect(cx - sz + 1.5f * s, cy - sz - 1.5f * s, sz * 2, sz * 2,
                              1.2f * s, 1.3f * s, fg);
            c.FillRect(cx - sz, cy - sz + 1.5f * s, sz * 2, 1.2f * s, fg);
        } else if (icon == 1) { // maximize
            c.StrokeRoundRect(cx - sz, cy - sz, sz * 2, sz * 2, 1.2f * s, 1.4f * s, fg);
        } else { // close
            c.Line(cx - sz + 0.5f, cy - sz + 0.5f, cx + sz - 0.5f, cy + sz - 0.5f, 1.4f * s, fg);
            c.Line(cx + sz - 0.5f, cy - sz + 0.5f, cx - sz + 0.5f, cy + sz - 0.5f, 1.4f * s, fg);
        }
    };
    btn(0, Hit::WindowMinimize, 0);
    btn(1, Hit::WindowMaximize, 1);
    btn(2, Hit::WindowClose, 2);

    // The pill background is a drag handle (registered first so the buttons win).
    AddRow(Hit::ControlBar, px, py, pillW, pillH);
    AddRow(Hit::WindowMinimize, px + pad, py + pad, bw, bh);
    AddRow(Hit::WindowMaximize, px + pad + (bw + gap), py + pad, bw, bh);
    AddRow(Hit::WindowClose, px + pad + (bw + gap) * 2, py + pad, bw, bh);
}

// ============================================================================
// Info bar (floating pill or docked strip)
// ============================================================================
// Geometry of the info bar in canvas pixels. Kept separate from the drawing so
// the fullscreen chrome hover zone knows where the (hidden) bar is.
void Overlay::MeasureInfoBar(Canvas& c, const OverlayInfo& info, const Settings& st) {
    const float s = scale_;
    const float pt = std::clamp(st.infoBarFontPt, 10, 24) * s;
    const float lineH = pt * 1.35f;

    const std::string meta = [&] {
        std::string m;
        auto add = [&](const std::string& v) {
            if (v.empty()) return;
            if (!m.empty()) m += "  \xC2\xB7  ";
            m += v;
        };
        add(info.position);
        add(info.dimensions);
        add(info.fileSize);
        add(info.zoom);
        if (info.gainMapSplit) add("A/B: JPEG | +gain map");
        return m;
    }();

    // Loading suffix, built once so the pill can be sized to fit it.
    std::string loadLabel;
    if (info.loading) {
        if (info.loadProgress >= 0.949f) {
            // Preview is complete; the full-resolution decode is still running.
            loadLabel = "Loading\xE2\x80\xA6";
        } else {
            char pbuf[32];
            std::snprintf(pbuf, sizeof pbuf, "Loading %d%%",
                          static_cast<int>(std::lround(info.loadProgress * 100.0f)));
            loadLabel = pbuf;
        }
    }
    const std::string metaShown =
        loadLabel.empty() ? meta : (meta + "  \xC2\xB7  " + loadLabel);

    const float nameW = c.TextWidth(info.fileName, pt, true);
    const float metaW = c.TextWidth(metaShown, pt * 0.92f, false);
    const float padX = 18 * s, padY = 10 * s;
    const float bw = std::max(nameW, metaW) + padX * 2;
    const float bh = lineH * 2 + padY * 2;
    infoBarW_ = bw;
    infoBarH_ = bh;

    if ((st.infoBarCorner & 7) == 4) {
        // Solid strip flush with the bottom edge.
        infoBarX_ = 0;
        infoBarY_ = h_ - bh;
    } else {
        // Floating pill: anchored to the configured corner.
        const float margin = 26 * s;
        const int corner = st.infoBarCorner & 3;
        const bool right = (corner == 1 || corner == 3);
        const bool top = (corner == 2 || corner == 3);
        infoBarX_ = right ? (w_ - bw - margin) : margin;
        infoBarY_ = top ? margin : (h_ - bh - margin);
    }
    infoBarTop_ = infoBarY_;
    infoBarBottom_ = infoBarY_ + bh;
}

void Overlay::DrawInfoBar(Canvas& c, const OverlayInfo& info, const Settings& st) {
    const float s = scale_;
    const float pt = std::clamp(st.infoBarFontPt, 10, 24) * s;
    const float lineH = pt * 1.35f;
    const Palette pal = MakePalette(st.lightTheme);

    MeasureInfoBar(c, info, st);
    const float bw = infoBarW_, bh = infoBarH_;
    const float padX = 18 * s, padY = 10 * s;

    const std::string meta = [&] {
        std::string m;
        auto add = [&](const std::string& v) {
            if (v.empty()) return;
            if (!m.empty()) m += "  \xC2\xB7  ";
            m += v;
        };
        add(info.position);
        add(info.dimensions);
        add(info.fileSize);
        add(info.zoom);
        if (info.gainMapSplit) add("A/B: JPEG | +gain map");
        return m;
    }();

    // Loading suffix, built once so the pill can be sized to fit it.
    std::string loadLabel;
    if (info.loading) {
        if (info.loadProgress >= 0.949f) {
            // Preview is complete; the full-resolution decode is still running.
            loadLabel = "Loading\xE2\x80\xA6";
        } else {
            char pbuf[32];
            std::snprintf(pbuf, sizeof pbuf, "Loading %d%%",
                          static_cast<int>(std::lround(info.loadProgress * 100.0f)));
            loadLabel = pbuf;
        }
    }
    const std::string metaShown =
        loadLabel.empty() ? meta : (meta + "  \xC2\xB7  " + loadLabel);

    if ((st.infoBarCorner & 7) == 4) {
        // Solid strip flush with the bottom edge.
        const float y = h_ - bh;
        c.FillRect(0, y, static_cast<float>(w_), bh, WithAlpha(pal.panelBg, 255));
        c.FillRect(0, y, static_cast<float>(w_), 1.0f * s, pal.panelBorder);
        const float cx = w_ * 0.5f;
        c.DrawTextCentered(cx, y + padY + pt * 0.82f, info.fileName, pt, pal.text, true);
        c.DrawTextCentered(cx, y + padY + lineH + pt * 0.76f, metaShown, pt * 0.92f, pal.textDim, false);
        if (info.loading) {
            const float f = std::clamp(info.loadProgress, 0.0f, 1.0f);
            c.FillRoundRect(cx - 100 * s, y + bh - 6 * s, 200 * s, 3 * s, 1.5f * s,
                            WithAlpha(pal.textDim, 60));
            if (f > 0.0f)
                c.FillRoundRect(cx - 100 * s, y + bh - 6 * s, 200 * s * f, 3 * s, 1.5f * s, pal.accent);
        }
        AddRow(Hit::InfoBar, 0, y, static_cast<float>(w_), bh);
        return;
    }

    // Floating pill: anchored to the configured corner.
    const float x = infoBarX_, y = infoBarY_;
    c.FillRoundRect(x + 0, y + 3 * s, bw, bh, 12 * s, WithAlpha(pal.shadow, 40));
    c.FillRoundRect(x, y, bw, bh, 12 * s, WithAlpha(pal.pillBg, st.lightTheme ? 235 : 210));
    c.StrokeRoundRect(x, y, bw, bh, 12 * s, 1.0f, pal.pillBorder);
    c.DrawTextCentered(x + bw * 0.5f, y + padY + pt * 0.82f, info.fileName, pt, pal.text, true);
    c.DrawTextCentered(x + bw * 0.5f, y + padY + lineH + pt * 0.76f, metaShown,
                       pt * 0.92f, pal.textDim, false);
    if (info.loading) {
        // Thin progress bar under the meta line.
        const float barY = y + bh - 7 * s;
        c.FillRoundRect(x + padX, barY, bw - padX * 2, 3 * s, 1.5f * s,
                        WithAlpha(pal.pillIcon, 50));
        const float f = std::clamp(info.loadProgress, 0.0f, 1.0f);
        if (f > 0.0f)
            c.FillRoundRect(x + padX, barY, (bw - padX * 2) * f, 3 * s, 1.5f * s, pal.accent);
    }
    // Swallow clicks on the pill so they do not reach the edge nav zones.
    AddRow(Hit::InfoBar, x, y, bw, bh);
}

const char* Overlay::CornerName(int corner) {
    switch (corner) {
        case 0: return "Bottom left";
        case 1: return "Bottom right";
        case 2: return "Top left";
        case 3: return "Top right";
        default: return "Below the image";
    }
}

// ============================================================================
// Settings panel
// ============================================================================
void Overlay::DrawSettings(Canvas& c, const Settings& st, int w, int h) {
    (void)c; (void)st; (void)w; (void)h;
}

// ============================================================================
// Animation playback controls (row above the info bar)
// ============================================================================
void Overlay::DrawPlayback(Canvas& c, const OverlayInfo& info, const Settings& st,
                           float cx, float y) {
    const float s = scale_;
    const Palette pal = MakePalette(st.lightTheme);
    const float rowH = 34 * s;
    const float bw = 30 * s;
    const float barW = std::min(260 * s, w_ * 0.5f);
    const float counterW = 76 * s;
    const float total = bw * 3 + 8 * s * 3 + barW + 14 * s + counterW;
    float x = cx - total * 0.5f;

    // strip
    c.FillRoundRect(x - 12 * s, y - 4 * s, total + 24 * s, rowH + 8 * s,
                    10 * s, WithAlpha(pal.pillBg, st.lightTheme ? 235 : 205));
    c.StrokeRoundRect(x - 12 * s, y - 4 * s, total + 24 * s, rowH + 8 * s,
                      10 * s, 1.0f, pal.pillBorder);

    auto btn = [&](Hit hit, int icon, float bx) {
        const bool hov = hover_ == hit;
        if (hov) c.FillRoundRect(bx, y, bw, rowH, 7 * s, pal.hover);
        const float ccx = bx + bw * 0.5f, ccy = y + rowH * 0.5f;
        const float g = 5.5f * s;
        Color fg = pal.pillIcon;
        if (icon == 0) { // previous frame: |<
            c.FillRect(ccx - g - 1.5f * s, ccy - g, 2.0f * s, g * 2, fg);
            c.Line(ccx + g, ccy - g, ccx - g + 2.5f * s, ccy, 2.0f * s, fg);
            c.Line(ccx - g + 2.5f * s, ccy, ccx + g, ccy + g, 2.0f * s, fg);
        } else if (icon == 1) { // play / pause
            if (info.playing) {
                c.FillRect(ccx - 4.5f * s, ccy - g, 3.0f * s, g * 2, fg);
                c.FillRect(ccx + 1.5f * s, ccy - g, 3.0f * s, g * 2, fg);
            } else {
                c.Line(ccx - 4 * s, ccy - g, ccx + g, ccy, 2.0f * s, fg);
                c.Line(ccx + g, ccy, ccx - 4 * s, ccy + g, 2.0f * s, fg);
                c.Line(ccx - 4 * s, ccy - g, ccx - 4 * s, ccy + g, 2.0f * s, fg);
            }
        } else { // next frame: >|
            c.Line(ccx - g, ccy - g, ccx + g - 2.5f * s, ccy, 2.0f * s, fg);
            c.Line(ccx + g - 2.5f * s, ccy, ccx - g, ccy + g, 2.0f * s, fg);
            c.FillRect(ccx + g - 0.5f * s, ccy - g, 2.0f * s, g * 2, fg);
        }
        AddRow(hit, bx, y, bw, rowH);
    };
    btn(Hit::PrevFrame, 0, x); x += bw + 8 * s;
    btn(Hit::PlayPause, 1, x); x += bw + 8 * s;
    btn(Hit::NextFrame, 2, x); x += bw + 8 * s;

    // seek bar
    const float trackY = y + rowH * 0.5f;
    const float trackH = 4.0f * s;
    c.FillRoundRect(x, trackY - trackH * 0.5f, barW, trackH, trackH * 0.5f,
                    WithAlpha(pal.pillIcon, 60));
    const uint32_t totalFrames = std::max(1u, info.totalFrames);
    const float frac = totalFrames > 1
                           ? static_cast<float>(info.frameIndex) /
                                 static_cast<float>(totalFrames - 1)
                           : 0.0f;
    const float f = std::clamp(frac, 0.0f, 1.0f);
    if (f > 0.0f)
        c.FillRoundRect(x, trackY - trackH * 0.5f, barW * f, trackH, trackH * 0.5f, pal.accent);
    const float thumbX = x + barW * f;
    c.FillCircle(thumbX, trackY, 6.0f * s, pal.accent);
    AddRow(Hit::SeekBar, x - 6 * s, trackY - 10 * s, barW + 12 * s, 20 * s);
    x += barW + 14 * s;

    // frame counter
    char buf[32];
    std::snprintf(buf, sizeof buf, "%u / %u", info.frameIndex + 1, totalFrames);
    c.DrawTextRight(x + counterW, trackY + 4.5f * s, buf, 12.0f * s, pal.textDim, false);
}

// ============================================================================
// Rename box (lower-centre card)
// ============================================================================
void Overlay::DrawRename(Canvas& c, const OverlayInfo& info, const Settings& st) {
    const float s = scale_;
    const Palette pal = MakePalette(st.lightTheme);
    const float pw = std::min(460 * s, w_ - 40 * s);
    const float px = (w_ - pw) * 0.5f;
    const float ph = 138 * s;
    const float py = std::max(12 * s, h_ - ph - 96 * s);

    c.FillRoundRect(px, py + 5 * s, pw, ph, 12 * s, WithAlpha(pal.shadow, 110));
    c.FillRoundRect(px, py, pw, ph, 12 * s, pal.panelBg);
    c.StrokeRoundRect(px, py, pw, ph, 12 * s, 1.0f, pal.panelBorder);

    c.DrawText(px + 18 * s, py + 30 * s, "Rename", 14.5f * s, pal.text, true);

    // input field
    const float fx = px + 18 * s, fy = py + 42 * s, fw = pw - 36 * s, fh = 34 * s;
    c.FillRoundRect(fx, fy, fw, fh, 7 * s, WithAlpha(Rgb(0x000000), st.lightTheme ? 20 : 90));
    c.StrokeRoundRect(fx, fy, fw, fh, 7 * s, 1.5f, pal.accent);
    // clip text horizontally (keep the caret visible)
    const float textPx = 13.5f * s;
    const float innerX = fx + 10 * s;
    const float innerW = fw - 20 * s;
    std::string shown = info.renameText;
    const size_t cursorByte = static_cast<size_t>(std::max(0, info.renameCursor));
    // draw selection-free text, then the caret at its byte offset
    c.DrawText(innerX, fy + fh * 0.5f + 5 * s, shown, textPx, pal.text, false);
    std::string before = shown.substr(0, std::min(cursorByte, shown.size()));
    const float caretX = innerX + c.TextWidth(before, textPx, false);
    c.FillRect(caretX, fy + 8 * s, 1.5f * s, fh - 16 * s, pal.text);
    AddRow(Hit::RenameField, fx, fy, fw, fh);

    if (!info.renameHint.empty())
        c.DrawText(px + 18 * s, fy + fh + 20 * s, info.renameHint, 11.5f * s, pal.accent, false);
    else
        c.DrawText(px + 18 * s, fy + fh + 20 * s, "Enter or Tab to rename \xC2\xB7 Esc to cancel",
                   11.5f * s, pal.textDim, false);

    // OK / Cancel buttons bottom-right
    const float bh = 30 * s, gap = 8 * s;
    const float okW = 68 * s, cancelW = 78 * s;
    const float bx2 = px + pw - 18 * s - cancelW;
    const float bx1 = bx2 - gap - okW;
    const float by = py + ph - bh - 14 * s;
    auto btn = [&](float bx, float bw, const std::string& label, Hit hit, bool primary) {
        const bool hov = hover_ == hit;
        Color bg = primary ? pal.accent : pal.controlBg;
        if (hov) bg = primary ? Mix(pal.accent, Rgb(0xFFFFFF), 0.18f) : WithAlpha(pal.hover, 50);
        c.FillRoundRect(bx, by, bw, bh, 7 * s, bg);
        if (!primary) c.StrokeRoundRect(bx, by, bw, bh, 7 * s, 1.0f, pal.controlBorder);
        c.DrawTextCentered(bx + bw * 0.5f, by + bh * 0.5f + 4.5f * s, label, 12.5f * s,
                           primary ? pal.onAccent : pal.text, false);
        AddRow(hit, bx, by, bw, bh);
    };
    btn(bx1, okW, "OK", Hit::RenameOk, true);
    btn(bx2, cancelW, "Cancel", Hit::RenameCancel, false);
}

// ============================================================================
// Context menu
// ============================================================================
void Overlay::DrawMenu(Canvas& c, const OverlayInfo& info, const Settings& st) {
    const float s = scale_;
    const Palette pal = MakePalette(st.lightTheme);
    struct Item { const char* label; Hit hit; const char* accel; };
    // Image-only entries are hidden on the blank (no file) state; Settings and
    // Exit stay so the context menu works without an image loaded.
    static const Item kAll[] = {
        {"Open with...", Hit::MenuOpen, ""},
        {"Copy path", Hit::MenuCopyPath, "Ctrl+Shift+C"},
        {"Show in file manager", Hit::MenuReveal, ""},
        {"Show EXIF info", Hit::MenuExif, ""},
        {"Rename", Hit::MenuRename, "R"},
        {"Delete", Hit::MenuDelete, "Del"},
        {"Settings", Hit::MenuSettings, "Ctrl+,"},
        {"Exit", Hit::MenuExit, ""},
    };
    Item items[std::size(kAll)];
    int n = 0;
    for (const auto& it : kAll) {
        if (!info.hasImage &&
            it.hit != Hit::MenuOpen && it.hit != Hit::MenuSettings &&
            it.hit != Hit::MenuExit)
            continue;
        items[n++] = it;
    }
    const float rowH = 30 * s;
    const float mw = 220 * s;
    const float mh = n * rowH + 12 * s;
    // clamp inside the window
    float mx = std::clamp(info.menuX, 4.0f * s, std::max(4.0f * s, w_ - mw - 4 * s));
    float my = std::clamp(info.menuY, 4.0f * s, std::max(4.0f * s, h_ - mh - 4 * s));

    c.FillRoundRect(mx, my + 4 * s, mw, mh, 10 * s, WithAlpha(pal.shadow, 120));
    c.FillRoundRect(mx, my, mw, mh, 10 * s, pal.panelBg);
    c.StrokeRoundRect(mx, my, mw, mh, 10 * s, 1.0f, pal.panelBorder);

    float ry = my + 6 * s;
    for (int i = 0; i < n; ++i) {
        const bool hov = hover_ == items[i].hit;
        if (hov) c.FillRoundRect(mx + 5 * s, ry, mw - 10 * s, rowH, 6 * s, pal.hover);
        c.DrawText(mx + 14 * s, ry + rowH * 0.5f + 4.5f * s, items[i].label, 12.5f * s,
                   pal.text, false);
        if (items[i].accel[0])
            c.DrawTextRight(mx + mw - 14 * s, ry + rowH * 0.5f + 4.5f * s, items[i].accel,
                            11.0f * s, pal.textDim, false);
        AddRow(items[i].hit, mx + 5 * s, ry, mw - 10 * s, rowH);
        ry += rowH;
    }
}

// ============================================================================
// EXIF info dialog (context menu > Show EXIF info)
// ============================================================================
void Overlay::DrawExif(Canvas& c, const Settings& st) {
    const float s = scale_;
    const Palette pal = MakePalette(st.lightTheme);
    const float pw = std::min(520 * s, w_ - 48 * s);
    const float padX = 24 * s;
    const float titleH = 50 * s;
    const float rowH = 24 * s;
    const float footerH = 52 * s;
    const float keyW = 150 * s;

    const int n = static_cast<int>(st.exifRows.size());
    // Fit inside the window; long lists are truncated to the visible rows.
    const float avail = h_ - 24 * s;
    const float maxRows = std::max(1, static_cast<int>((avail - titleH - footerH - 16 * s) / rowH));
    const int rows = std::min(n, static_cast<int>(maxRows));
    const float ph = titleH + rows * rowH + footerH + 10 * s;
    const float px = (w_ - pw) * 0.5f;
    const float y = std::max(12 * s, (h_ - ph) * 0.5f);

    c.FillRoundRect(px, y + 5 * s, pw, ph, 14 * s, WithAlpha(pal.shadow, 100));
    c.FillRoundRect(px, y, pw, ph, 14 * s, pal.panelBg);
    c.StrokeRoundRect(px, y, pw, ph, 14 * s, 1.0f, pal.panelBorder);

    c.DrawText(px + padX, y + 34 * s, "EXIF info", 17 * s, pal.text, true);

    float ry = y + titleH;
    if (n == 0) {
        c.DrawText(px + padX, ry + rowH * 0.5f + 4 * s, "No EXIF metadata in this file.",
                   12.5f * s, pal.textDim, false);
    }
    for (int i = 0; i < rows; ++i) {
        const std::string& k = st.exifRows[static_cast<size_t>(i)].first;
        std::string v = st.exifRows[static_cast<size_t>(i)].second;
        c.DrawText(px + padX, ry + rowH * 0.5f + 4 * s, k, 11.5f * s, pal.textDim, false);
        // Truncate the value to the remaining width (UTF-8 aware).
        const float maxW = pw - padX - keyW - padX;
        while (!v.empty() && c.TextWidth(v, 12.5f * s, false) > maxW) {
            v.pop_back();
            while (!v.empty() && (static_cast<unsigned char>(v.back()) & 0xC0) == 0x80) v.pop_back();
        }
        c.DrawText(px + padX + keyW, ry + rowH * 0.5f + 4 * s, v, 12.5f * s, pal.text, false);
        ry += rowH;
    }
    if (rows < n) {
        c.DrawText(px + padX, ry + rowH * 0.5f + 4 * s,
                   "... " + std::to_string(n - rows) + " more", 11.5f * s, pal.textDim, false);
    }

    // Close button.
    const float bw = 96 * s, bh = 32 * s;
    const float bx = px + (pw - bw) * 0.5f;
    const float by = y + ph - bh - 12 * s;
    c.FillRoundRect(bx, by, bw, bh, 7 * s,
                    hover_ == Hit::AboutOk ? Mix(pal.accent, Rgb(0xFFFFFF), 0.15f)
                                           : pal.accent);
    c.DrawTextCentered(bx + bw * 0.5f, by + bh * 0.5f + 4.5f * s, "Close", 12.5f * s,
                       pal.onAccent, false);
    AddRow(Hit::AboutOk, bx, by, bw, bh);
}

// ============================================================================
// Keyboard shortcuts page (opened from the settings "?")
// ============================================================================
void Overlay::DrawHelp(Canvas& c, const Settings& st) {
    const float s = scale_;
    const Palette pal = MakePalette(st.lightTheme);
    const float pw = std::min(620 * s, w_ - 48 * s);
    const float px = (w_ - pw) * 0.5f;
    const float padX = 26 * s;
    const float titleH = 54 * s;
    const float footerH = 52 * s;
    const float rowH = 26 * s;

    struct Entry { const char* keys; const char* what; };
    const Entry entries[] = {
        {"Right / Left, D / A", "next / previous file"},
        {"PageDown / PageUp", "next / previous file"},
        {"Home / End", "first / last file"},
        {"Wheel, W / S, + / -", "zoom in / out"},
        {"Up / Down", "zoom in / out"},
        {"Q", "100%"},
        {"E", "fit to window"},
        {"Space", "fit / 100%"},
        {"Drag", "pan"},
        {"F11 / F", "fullscreen"},
        {"X", "play / pause animation"},
        {"Z / C", "step frame back / forward"},
        {"I", "show / hide info bar"},
        {"R", "rename"},
        {"Delete", "move to trash"},
        {"Ctrl+,", "settings"},
        {"Esc", "close"},
    };
    const int n = static_cast<int>(std::size(entries));
    const int rowsPerCol = (n + 1) / 2;
    const float bodyH = rowsPerCol * rowH + 12 * s;
    const float ph = std::min(h_ - 24 * s, titleH + bodyH + footerH);
    const float y = std::max(12 * s, (h_ - ph) * 0.5f);

    c.FillRoundRect(px, y + 5 * s, pw, ph, 14 * s, WithAlpha(pal.shadow, 90));
    c.FillRoundRect(px, y, pw, ph, 14 * s, pal.panelBg);
    c.StrokeRoundRect(px, y, pw, ph, 14 * s, 1.0f, pal.panelBorder);

    c.DrawText(px + padX, y + 35 * s, "Keyboard shortcuts", 19 * s, pal.text, true);

    const float cbS = 30 * s;
    const float cbX = px + pw - cbS - 14 * s, cbY = y + 12 * s;
    if (hover_ == Hit::HelpClose)
        c.FillCircle(cbX + cbS * 0.5f, cbY + cbS * 0.5f, cbS * 0.5f, pal.hover);
    const float ccx = cbX + cbS * 0.5f, ccy = cbY + cbS * 0.5f, cs = 5.5f * s;
    c.Line(ccx - cs, ccy - cs, ccx + cs, ccy + cs, 1.6f * s, pal.text);
    c.Line(ccx + cs, ccy - cs, ccx - cs, ccy + cs, 1.6f * s, pal.text);
    AddRow(Hit::HelpClose, cbX, cbY, cbS, cbS);

    const float colW = (pw - padX * 2 - 24 * s) * 0.5f;
    for (int i = 0; i < n; ++i) {
        const int col = i / rowsPerCol;
        const int row = i % rowsPerCol;
        const float ex = px + padX + col * (colW + 24 * s);
        const float ey = y + titleH + 8 * s + row * rowH;
        // key chip
        const float kw = c.TextWidth(entries[i].keys, 11.5f * s, false) + 14 * s;
        c.FillRoundRect(ex, ey, kw, rowH - 6 * s, 5 * s, pal.controlBg);
        c.StrokeRoundRect(ex, ey, kw, rowH - 6 * s, 5 * s, 1.0f, pal.controlBorder);
        c.DrawText(ex + 7 * s, ey + (rowH - 6 * s) * 0.5f + 4 * s, entries[i].keys,
                   11.5f * s, pal.text, false);
        c.DrawText(ex + kw + 10 * s, ey + (rowH - 6 * s) * 0.5f + 4 * s, entries[i].what,
                   12.0f * s, pal.textDim, false);
    }

    // close button
    const float bh = 32 * s, bw = 92 * s;
    const float bx = px + (pw - bw) * 0.5f;
    const float by = y + ph - bh - 12 * s;
    c.FillRoundRect(bx, by, bw, bh, 7 * s, hover_ == Hit::HelpClose
                                              ? Mix(pal.accent, Rgb(0xFFFFFF), 0.15f)
                                              : pal.accent);
    c.DrawTextCentered(bx + bw * 0.5f, by + bh * 0.5f + 4.5f * s, "Close", 12.5f * s,
                       pal.onAccent, false);
    AddRow(Hit::HelpClose, bx, by, bw, bh);
}

// ============================================================================
// About dialog (Settings > About / footer "About")
// ============================================================================
void Overlay::DrawAbout(Canvas& c, const Settings& st) {
    const float s = scale_;
    const Palette pal = MakePalette(st.lightTheme);
    const float pw = std::min(420 * s, w_ - 48 * s);
    const float ph = 266 * s;
    const float px = (w_ - pw) * 0.5f;
    const float y = std::max(12 * s, (h_ - ph) * 0.5f);
    const float padX = 26 * s;

    c.FillRoundRect(px, y + 6 * s, pw, ph, 14 * s, WithAlpha(pal.shadow, 90));
    c.FillRoundRect(px, y, pw, ph, 14 * s, pal.panelBg);
    c.StrokeRoundRect(px, y, pw, ph, 14 * s, 1.0f, pal.panelBorder);

    c.DrawText(px + padX, y + 38 * s, "About Starview", 18 * s, pal.text, true);
    c.DrawText(px + padX, y + 72 * s, "Version " + st.version, 13.5f * s, pal.text, false);
    c.DrawText(px + padX, y + 100 * s, "Author: " + st.author, 13.0f * s, pal.textDim, false);
    c.DrawText(px + padX, y + 124 * s, "Email: " + st.email, 13.0f * s, pal.textDim, false);
    c.DrawText(px + padX, y + 152 * s, "Ultra fast image viewer, with HDR and RAW support", 11.0f * s, pal.textDim, false);
    c.DrawText(px + padX, y + 176 * s, "Hard fork of QuickView by justnullname", 11.0f * s, pal.textDim, false);
    c.DrawText(px + padX, y + 198 * s, "GPL-3.0-or-later", 11.0f * s, pal.textDim, false);

    const float bw = 96 * s, bh = 32 * s;
    const float bx = px + (pw - bw) * 0.5f;
    const float by = y + ph - bh - 14 * s;
    c.FillRoundRect(bx, by, bw, bh, 7 * s,
                    hover_ == Hit::AboutOk ? Mix(pal.accent, Rgb(0xFFFFFF), 0.15f)
                                           : pal.accent);
    c.DrawTextCentered(bx + bw * 0.5f, by + bh * 0.5f + 4.5f * s, "Close", 12.5f * s,
                       pal.onAccent, false);
    AddRow(Hit::AboutOk, bx, by, bw, bh);
}

// ============================================================================
// First-run welcome dialog: offers to make Starview the default image viewer.
// Shown once (Settings.firstRun), independent of the settings panel.
// ============================================================================
void Overlay::DrawFirstRun(Canvas& c, const Settings& st) {
    const float s = scale_;
    const Palette pal = MakePalette(st.lightTheme);
    const float pw = std::min(520 * s, w_ - 48 * s);
    const float ph = 250 * s;
    const float px = (w_ - pw) * 0.5f;
    const float y = std::max(12 * s, (h_ - ph) * 0.5f);
    const float padX = 30 * s;

    c.FillRoundRect(px, y + 6 * s, pw, ph, 14 * s, WithAlpha(pal.shadow, 110));
    c.FillRoundRect(px, y, pw, ph, 14 * s, pal.panelBg);
    c.StrokeRoundRect(px, y, pw, ph, 14 * s, 1.0f, pal.panelBorder);

    c.DrawText(px + padX, y + 42 * s, "Welcome to Starview", 20 * s, pal.text, true);
    c.DrawText(px + padX, y + 86 * s, "Make Starview the default app for all image types", 13.5f * s,
               pal.text, false);
    c.DrawText(px + padX, y + 112 * s, "JPG, PNG, WebP, AVIF, JXL, HEIC, TIFF, RAW and more", 12.0f * s,
               pal.textDim, false);
    c.DrawText(px + padX, y + 138 * s, "You can change this later in Settings.", 12.0f * s,
               pal.textDim, false);

    const float bh = 36 * s, bwA = 214 * s, bwB = 116 * s, gap = 12 * s;
    const float total = bwA + bwB + gap;
    const float bx = px + (pw - total) * 0.5f;
    const float by = y + ph - bh - 25 * s;

    // Primary: set as default
    {
        const bool hov = hover_ == Hit::FirstRunSetDefault;
        c.FillRoundRect(bx, by, bwA, bh, 8 * s,
                        hov ? Mix(pal.accent, Rgb(0xFFFFFF), 0.15f) : pal.accent);
        c.DrawTextCentered(bx + bwA * 0.5f, by + bh * 0.5f + 4.5f * s, "Set as default viewer",
                           13.0f * s, pal.onAccent, true);
        AddRow(Hit::FirstRunSetDefault, bx, by, bwA, bh);
    }
    // Secondary: skip
    {
        const float bx2 = bx + bwA + gap;
        const bool hov = hover_ == Hit::FirstRunSkip;
        c.FillRoundRect(bx2, by, bwB, bh, 8 * s, hov ? pal.hover : pal.controlBg);
        c.StrokeRoundRect(bx2, by, bwB, bh, 8 * s, 1.0f, pal.controlBorder);
        c.DrawTextCentered(bx2 + bwB * 0.5f, by + bh * 0.5f + 4.5f * s, "Not now",
                           13.0f * s, pal.text, false);
        AddRow(Hit::FirstRunSkip, bx2, by, bwB, bh);
    }
}

// ============================================================================
// Left/right edge hot zones: click or tap a corner-side strip to step to the
// previous / next image in the folder. Invisible until hovered; the chevron
// pill appears on hover.
// ============================================================================
void Overlay::DrawNavZones(Canvas& c, const Settings& st, bool hoverPrev, bool hoverNext) {
    const float s = scale_;
    const Palette pal = MakePalette(st.lightTheme);
    const float zoneW = std::min(72 * s, w_ * 0.08f);
    const float zoneH = static_cast<float>(h_);
    auto chevron = [&](float cx, float cy, float dir, Color col) {
        // dir = -1 -> point left, +1 -> point right
        const float a = 7.5f * s;
        c.Line(cx - dir * a * 0.5f, cy - a, cx + dir * a * 0.5f, cy, 2.0f * s, col);
        c.Line(cx + dir * a * 0.5f, cy, cx - dir * a * 0.5f, cy + a, 2.0f * s, col);
    };
    const float pillR = 20 * s;
    if (hoverPrev) {
        const float cx = zoneW * 0.55f, cy = zoneH * 0.5f;
        c.FillCircle(cx, cy, pillR, WithAlpha(pal.pillBg, 210));
        chevron(cx, cy, -1.0f, pal.pillIcon);
    }
    if (hoverNext) {
        const float cx = static_cast<float>(w_) - zoneW * 0.55f, cy = zoneH * 0.5f;
        c.FillCircle(cx, cy, pillR, WithAlpha(pal.pillBg, 210));
        chevron(cx, cy, 1.0f, pal.pillIcon);
    }
    // Hit zones are added AFTER drawing so their rects are live; they are
    // registered before the info bar / dialogs, which are added later in the
    // row list and therefore win when they overlap (topmost-added-first).
    AddRow(Hit::NavPrev, 0, 0, zoneW, zoneH);
    AddRow(Hit::NavNext, static_cast<float>(w_) - zoneW, 0, zoneW, zoneH);
}

// True when the canvas-space point is over the info bar or the control pill
// area. In fullscreen, hovering here is what reveals the chrome.
bool Overlay::MouseInChromeZone(float x, float y) const {
    // Control pill: top-right (same geometry as DrawWindowControls).
    {
        const float s = scale_;
        const float pillW = svui::ControlPill::kW * s;
        const float pillH = svui::ControlPill::kH * s;
        const float m = svui::ControlPill::kMargin * s;
        const float px = w_ - pillW - m;
        const float py = m;
        // Slightly generous around the pill so it is easy to hit when hidden.
        const float pad = 4 * s;
        if (x >= px - pad && x < px + pillW + pad && y >= py - pad && y < py + pillH + pad)
            return true;
    }
    // Info bar: its own area plus the strip along the bottom edge, so the
    // chrome also pops up when the pointer just reaches the bottom border.
    if (infoBarW_ > 0 && infoBarH_ > 0) {
        const float pad = 4 * scale_;
        if (x >= infoBarX_ - pad && x < infoBarX_ + infoBarW_ + pad &&
            y >= infoBarY_ - pad && y < infoBarY_ + infoBarH_ + pad)
            return true;
    }
    if (y >= static_cast<float>(h_) - 24.0f * scale_) return true;
    return false;
}

bool Overlay::Render(const OverlayInfo& info, const Settings& st, float windowW,
                     float windowH) {
    (void)windowW; (void)windowH;
    // Keep the previous hit rects until we actually re-render, otherwise a
    // clean frame would leave the overlay with no clickable targets.
    if (!dirty_ && canvas_.Width() == w_ && canvas_.Height() == h_) return false;
    rows_.clear();
    dirty_ = false;
    canvas_.Clear(Color{0, 0, 0, 0});

    Palette pal = MakePalette(st.lightTheme);
    const float s = scale_;

    infoBarTop_ = h_ - 90 * s;
    infoBarBottom_ = h_;
    // Fullscreen: chrome (info bar + control pill) stays hidden until the
    // pointer hovers over their area (Overlay::chromeRevealed), so the image
    // gets the whole panel. Measure the info bar even while hidden so the
    // hover zone is known.
    const bool chrome = !fullscreen || chromeRevealed;
    const bool normal = !st.settingsOpen && !st.firstRun && !info.renaming && !info.menuOpen;
    if (info.hasImage) MeasureInfoBar(canvas_, info, st);
    // Left/right edge navigation (click or touch) — normal viewing only, so
    // dialogs/menus/rename keep their own hit areas.
    if (normal && info.hasImage && info.canNavigate)
        DrawNavZones(canvas_, st, hover_ == Hit::NavPrev, hover_ == Hit::NavNext);
    if (normal && chrome && info.hasImage) DrawWindowControls(canvas_, info, st);
    if (normal && st.showInfoBar && chrome) DrawInfoBar(canvas_, info, st);
    if (normal && info.animated && st.showPlaybackControls) {
        // Above the info bar when visible, otherwise just above the bottom edge.
        const float py = (st.showInfoBar && chrome ? infoBarTop_
                                                   : static_cast<float>(h_) - 30 * s) - 48 * s;
        DrawPlayback(canvas_, info, st, w_ * 0.5f, std::max(6.0f * s, py));
    }
    if (info.renaming) DrawRename(canvas_, info, st);
    if (info.menuOpen) DrawMenu(canvas_, info, st);

    if (st.exifOpen) {
        // Dim backdrop + modal dialog (context menu > Show EXIF info).
        canvas_.FillRect(0, 0, static_cast<float>(w_), static_cast<float>(h_), pal.dim);
        AddRow(Hit::SettingsBackdrop, 0, 0, static_cast<float>(w_), static_cast<float>(h_));
        DrawExif(canvas_, st);
        return true;
    }

    if (st.firstRun) {
        // Dim backdrop + modal dialog.
        canvas_.FillRect(0, 0, static_cast<float>(w_), static_cast<float>(h_), pal.dim);
        AddRow(Hit::SettingsBackdrop, 0, 0, static_cast<float>(w_), static_cast<float>(h_));
        DrawFirstRun(canvas_, st);
        return true;
    }

    if (st.settingsOpen) {
        // dim backdrop
        canvas_.FillRect(0, 0, static_cast<float>(w_), static_cast<float>(h_),
                         pal.dim);
        AddRow(Hit::SettingsBackdrop, 0, 0, static_cast<float>(w_),
               static_cast<float>(h_));
        if (st.helpOpen) {
            DrawHelp(canvas_, st);
            return true;
        }
        if (st.aboutOpen) {
            DrawAbout(canvas_, st);
            return true;
        }

        const float pw = std::min(600 * s, w_ - 48 * s);
        const float px = (w_ - pw) * 0.5f;
        const float padX = 26 * s;
        const float titleH = 54 * s;
        const float tabH = 44 * s;
        const int nRows = (st.tab == 0) ? 8 : 8;
        const float footerH = 62 * s;
        // Fit the card inside the window: shrink the rows on short windows
        // instead of letting the panel run off the bottom edge.
        const float avail = h_ - 24 * s;
        float rowH = 46 * s;
        const float fixedH = titleH + tabH + footerH + 14 * s;
        if (fixedH + rowH * nRows > avail) {
            rowH = std::max(30 * s, (avail - fixedH) / nRows);
        }
        const float ph = std::min(avail, fixedH + rowH * nRows);
        const float y = std::max(12 * s, (h_ - ph) * 0.5f);

        // drop shadow + card
        canvas_.FillRoundRect(px + 0, y + 6 * s, pw, ph, 14 * s, WithAlpha(pal.shadow, 90));
        canvas_.FillRoundRect(px, y, pw, ph, 14 * s, pal.panelBg);
        canvas_.StrokeRoundRect(px, y, pw, ph, 14 * s, 1.0f, pal.panelBorder);

        // header
        canvas_.DrawText(px + padX, y + 35 * s, "Settings", 19 * s, pal.text, true);
        // close button (x) at right
        const float cbS = 30 * s;
        const float cbX = px + pw - cbS - 14 * s, cbY = y + 12 * s;
        const bool cbHov = hover_ == Hit::SettingsClose;
        if (cbHov) canvas_.FillCircle(cbX + cbS * 0.5f, cbY + cbS * 0.5f, cbS * 0.5f, pal.hover);
        const float ccx = cbX + cbS * 0.5f, ccy = cbY + cbS * 0.5f, cs = 5.5f * s;
        canvas_.Line(ccx - cs, ccy - cs, ccx + cs, ccy + cs, 1.6f * s, pal.text);
        canvas_.Line(ccx + cs, ccy - cs, ccx - cs, ccy + cs, 1.6f * s, pal.text);
        AddRow(Hit::SettingsClose, cbX, cbY, cbS, cbS);

        // "?" help button to the left of the close button
        const float hbX = cbX - cbS - 6 * s, hbY = cbY;
        const bool hbHov = hover_ == Hit::SettingsHelp;
        if (hbHov) canvas_.FillCircle(hbX + cbS * 0.5f, hbY + cbS * 0.5f, cbS * 0.5f, pal.hover);
        canvas_.StrokeRoundRect(hbX + cbS * 0.5f - 7.5f * s, hbY + cbS * 0.5f - 7.5f * s,
                                15 * s, 15 * s, 7.5f * s, 1.5f * s, pal.text);
        canvas_.DrawTextCentered(hbX + cbS * 0.5f, hbY + cbS * 0.5f + 4.5f * s, "?",
                                 12.5f * s, pal.text, true);
        AddRow(Hit::SettingsHelp, hbX, hbY, cbS, cbS);

        // tabs
        const float tabY = y + titleH;
        const float tabW = 110 * s;
        auto drawTab = [&](int idx, const std::string& label, Hit hit) {
            const float tx = px + padX + idx * tabW;
            const bool active = (st.tab == idx);
            Color tc = active ? pal.text : pal.textDim;
            if (hover_ == hit && !active) tc = pal.text;
            canvas_.DrawTextCentered(tx + tabW * 0.5f, tabY + 26 * s, label, 14.5f * s, tc, active);
            if (active)
                canvas_.FillRoundRect(tx + 10 * s, tabY + tabH - 3 * s, tabW - 20 * s, 2.5f * s, 1.5f * s, pal.accent);
            AddRow(hit, tx, tabY, tabW, tabH);
        };
        drawTab(0, "Visual", Hit::SettingsTabVisual);
        drawTab(1, "Behaviour", Hit::SettingsTabBehaviour);
        canvas_.FillRect(px + padX, tabY + tabH, pw - padX * 2, 1.0f, pal.panelBorder);

        // ---- rows -----------------------------------------------------------
        float ry = tabY + tabH + 8 * s;
        auto rowRect = [&](Hit hit) -> Row {
            Row r{hit, px + padX, ry, pw - padX * 2, rowH};
            return r;
        };

        // row helper: label + toggle
        auto toggleRow = [&](Hit hit, const std::string& label, bool on,
                             const std::string& hint = "") {
            Row r = rowRect(hit);
            const bool hov = hover_ == hit;
            if (hov) canvas_.FillRoundRect(r.x, r.y + 2 * s, r.w, r.h - 4 * s, 8 * s, pal.hover);
            const std::string full = hint.empty() ? label : label + " (" + hint + ")";
            canvas_.DrawText(r.x + 10 * s, r.y + r.h * 0.5f + 5 * s, full, 13.5f * s,
                             pal.text, false);
            // switch at right
            const float sw = 42 * s, sh = 24 * s;
            const float sx = r.x + r.w - sw - 8 * s, sy = r.y + (r.h - sh) * 0.5f;
            canvas_.FillRoundRect(sx, sy, sw, sh, sh * 0.5f, on ? pal.accent : pal.controlBorder);
            const float knobR = sh * 0.5f - 3 * s;
            const float kx = on ? sx + sw - sh * 0.5f : sx + sh * 0.5f;
            canvas_.FillCircle(kx, sy + sh * 0.5f, knobR, pal.onAccent);
            AddRow(hit, r.x, r.y, r.w, r.h);
            ry += rowH;
        };

        if (st.tab == 0) {
            toggleRow(Hit::RowTheme, "Theme", st.lightTheme);
            toggleRow(Hit::RowInfoBar, "Show info bar", st.showInfoBar, "I");

            // stepper row: info bar text size
            Row r = rowRect(Hit::RowFontDec);
            canvas_.DrawText(r.x + 10 * s, r.y + r.h * 0.5f + 5 * s, "Info bar text size",
                             13.5f * s, pal.text, false);
            const float bw = 150 * s;
            const float bx = r.x + r.w - bw - 8 * s;
            const float by = r.y + 6 * s, bh = r.h - 12 * s;
            canvas_.FillRoundRect(bx, by, bw, bh, 8 * s, pal.controlBg);
            canvas_.StrokeRoundRect(bx, by, bw, bh, 8 * s, 1.0f, pal.controlBorder);
                        char vbuf[16];
            std::snprintf(vbuf, sizeof vbuf, "%d pt", st.infoBarFontPt);
            canvas_.DrawTextCentered(bx + bw * 0.5f, r.y + r.h * 0.5f + 5 * s, vbuf,
                                     13 * s, pal.text, false);
            // chevrons
            const float chx1 = bx + 16 * s, chx2 = bx + bw - 16 * s, chy = r.y + r.h * 0.5f;
            const bool hL = hover_ == Hit::RowFontDec, hR = hover_ == Hit::RowFontInc;
            if (hL) canvas_.FillRoundRect(bx, by, 30 * s, bh, 8 * s, pal.hover);
            if (hR) canvas_.FillRoundRect(bx + bw - 30 * s, by, 30 * s, bh, 8 * s, pal.hover);
            canvas_.Line(chx1 - 3 * s, chy - 5 * s, chx1 - 7 * s, chy, 1.5f * s, pal.text);
            canvas_.Line(chx1 - 7 * s, chy, chx1 - 3 * s, chy + 5 * s, 1.5f * s, pal.text);
            canvas_.Line(chx2 + 3 * s, chy - 5 * s, chx2 + 7 * s, chy, 1.5f * s, pal.text);
            canvas_.Line(chx2 + 7 * s, chy, chx2 + 3 * s, chy + 5 * s, 1.5f * s, pal.text);
            AddRow(Hit::RowFontDec, bx, by, 30 * s, bh);
            AddRow(Hit::RowFontInc, bx + bw - 30 * s, by, 30 * s, bh);
            ry += rowH;

            // info bar corner stepper
            Row cr = rowRect(Hit::RowInfoCornerPrev);
            canvas_.DrawText(cr.x + 10 * s, cr.y + cr.h * 0.5f + 5 * s, "Info bar position",
                             13.5f * s, pal.text, false);
            const float cbw2 = 150 * s;
            const float cbx2 = cr.x + cr.w - cbw2 - 8 * s;
            const float cby2 = cr.y + 6 * s, cbh2 = cr.h - 12 * s;
            canvas_.FillRoundRect(cbx2, cby2, cbw2, cbh2, 8 * s, pal.controlBg);
            canvas_.StrokeRoundRect(cbx2, cby2, cbw2, cbh2, 8 * s, 1.0f, pal.controlBorder);
            canvas_.DrawTextCentered(cbx2 + cbw2 * 0.5f, cr.y + cr.h * 0.5f + 5 * s,
                                     CornerName(st.infoBarCorner), 12.5f * s, pal.text, false);
            {
                const float cc1 = cbx2 + 16 * s, cc2 = cbx2 + cbw2 - 16 * s, ccy = cr.y + cr.h * 0.5f;
                const bool hL = hover_ == Hit::RowInfoCornerPrev, hR = hover_ == Hit::RowInfoCornerNext;
                if (hL) canvas_.FillRoundRect(cbx2, cby2, 30 * s, cbh2, 8 * s, pal.hover);
                if (hR) canvas_.FillRoundRect(cbx2 + cbw2 - 30 * s, cby2, 30 * s, cbh2, 8 * s, pal.hover);
                canvas_.Line(cc1 - 3 * s, ccy - 5 * s, cc1 - 7 * s, ccy, 1.5f * s, pal.text);
                canvas_.Line(cc1 - 7 * s, ccy, cc1 - 3 * s, ccy + 5 * s, 1.5f * s, pal.text);
                canvas_.Line(cc2 + 3 * s, ccy - 5 * s, cc2 + 7 * s, ccy, 1.5f * s, pal.text);
                canvas_.Line(cc2 + 7 * s, ccy, cc2 + 3 * s, ccy + 5 * s, 1.5f * s, pal.text);
            }
            AddRow(Hit::RowInfoCornerPrev, cbx2, cby2, 30 * s, cbh2);
            AddRow(Hit::RowInfoCornerNext, cbx2 + cbw2 - 30 * s, cby2, 30 * s, cbh2);
            ry += rowH;

            // GPU picker row
            Row gr = rowRect(Hit::RowGpuPrev);
            canvas_.DrawText(gr.x + 10 * s, gr.y + gr.h * 0.5f + 5 * s, "Graphics card",
                             13.5f * s, pal.text, false);
            const float gbw = 280 * s;
            const float gbx = gr.x + gr.w - gbw - 8 * s;
            const float gby = gr.y + 6 * s, gbh = gr.h - 12 * s;
            canvas_.FillRoundRect(gbx, gby, gbw, gbh, 8 * s, pal.controlBg);
            canvas_.StrokeRoundRect(gbx, gby, gbw, gbh, 8 * s, 1.0f, pal.controlBorder);
            std::string gpuLabel = "auto";
            if (st.gpuIndex >= 0 && st.gpuIndex < (int)st.gpuOptions.size())
                gpuLabel = st.gpuOptions[st.gpuIndex].label;
            else
                gpuLabel = st.gpuPreference;
            // clip label to fit
            float avail = gbw - 58 * s;
            while (!gpuLabel.empty() && canvas_.TextWidth(gpuLabel, 12.5f * s, false) > avail) {
                gpuLabel.pop_back();
                // avoid cutting a multi-byte sequence in half
                while (!gpuLabel.empty() && ((unsigned char)gpuLabel.back() & 0xC0) == 0x80)
                    gpuLabel.pop_back();
            }
            const bool hP = hover_ == Hit::RowGpuPrev, hN = hover_ == Hit::RowGpuNext;
            if (hP) canvas_.FillRoundRect(gbx, gby, 30 * s, gbh, 8 * s, pal.hover);
            if (hN) canvas_.FillRoundRect(gbx + gbw - 30 * s, gby, 30 * s, gbh, 8 * s, pal.hover);
            const float gc1 = gbx + 16 * s, gc2 = gbx + gbw - 16 * s, gcy = gr.y + gr.h * 0.5f;
            canvas_.Line(gc1 - 3 * s, gcy - 5 * s, gc1 - 7 * s, gcy, 1.5f * s, pal.text);
            canvas_.Line(gc1 - 7 * s, gcy, gc1 - 3 * s, gcy + 5 * s, 1.5f * s, pal.text);
            canvas_.Line(gc2 + 3 * s, gcy - 5 * s, gc2 + 7 * s, gcy, 1.5f * s, pal.text);
            canvas_.Line(gc2 + 7 * s, gcy, gc2 + 3 * s, gcy + 5 * s, 1.5f * s, pal.text);
            canvas_.DrawTextCentered(gbx + gbw * 0.5f, gr.y + gr.h * 0.5f + 5 * s, gpuLabel,
                                     12.5f * s, pal.text, false);
            AddRow(Hit::RowGpuPrev, gbx, gby, 30 * s, gbh);
            AddRow(Hit::RowGpuNext, gbx + gbw - 30 * s, gby, 30 * s, gbh);
            ry += rowH;

            // docked-only extra row (space filler / hint)
            Row hint = rowRect(Hit::None);
            canvas_.DrawText(hint.x + 10 * s, hint.y + hint.h * 0.5f + 4 * s,
                             "HDR output follows the display; the card is used for presentation.",
                             11.5f * s, pal.textDim, false);
            ry += rowH * 0.8f;
        } else {
            toggleRow(Hit::RowResizeOnBrowse, "Resize window on browse", st.resizeWindowOnBrowse);
            toggleRow(Hit::RowMaximizeFullscreen, "Maximize goes full screen", st.maximizeIsFullscreen);
            toggleRow(Hit::RowZoomBelow100, "Allow zoom past window", st.allowZoomBelow100);
            toggleRow(Hit::RowAllowMultiInstance, "Allow multiple instances", st.allowMultipleInstances);
            toggleRow(Hit::RowAlwaysOnTop, "Always on top", st.alwaysOnTop);

            // Set as default viewer: a button row (not a toggle).
            Row dr = rowRect(Hit::RowSetDefaultViewer);
            {
                const bool hov = hover_ == Hit::RowSetDefaultViewer;
                if (hov) canvas_.FillRoundRect(dr.x, dr.y + 2 * s, dr.w, dr.h - 4 * s, 8 * s, pal.hover);
                canvas_.DrawText(dr.x + 10 * s, dr.y + dr.h * 0.5f + 5 * s,
                                 "Set as default image viewer", 13.5f * s, pal.text, false);
                const float bw = 132 * s, bh = dr.h - 14 * s;
                const float bx = dr.x + dr.w - bw - 8 * s;
                const float by = dr.y + (dr.h - bh) * 0.5f;
                canvas_.FillRoundRect(bx, by, bw, bh, 8 * s, pal.accent);
                canvas_.DrawTextCentered(bx + bw * 0.5f, by + bh * 0.5f + 4.5f * s,
                                         "Set as default", 12.0f * s, pal.onAccent, true);
                AddRow(Hit::RowSetDefaultViewer, dr.x, dr.y, dr.w, dr.h);
                ry += rowH;
            }
            if (!st.defaultViewerResult.empty()) {
                Row status = rowRect(Hit::None);
                canvas_.DrawText(status.x + 10 * s, status.y + status.h * 0.5f + 4 * s,
                                 st.defaultViewerResult, 11.5f * s, pal.textDim, false);
                ry += rowH * 0.8f;
            }

            Row r = rowRect(Hit::RowAbout);
            canvas_.DrawText(r.x + 10 * s, r.y + r.h * 0.5f + 5 * s, "About Starview",
                             13.5f * s, pal.text, false);
            canvas_.DrawTextRight(r.x + r.w - 10 * s, r.y + r.h * 0.5f + 5 * s,
                                  "v" + st.version, 12.5f * s, pal.textDim, false);
            AddRow(Hit::RowAbout, r.x, r.y, r.w, r.h);
            ry += rowH;
        }

        // footer buttons
        const float fy = y + ph - footerH + 10 * s;
        const float fh = 34 * s;
        auto footerBtn = [&](float bx, float bw, const std::string& label, Hit hit) {
            const bool hov = hover_ == hit;
            canvas_.FillRoundRect(bx, fy, bw, fh, 8 * s, hov ? WithAlpha(pal.hover, 40) : pal.controlBg);
            canvas_.StrokeRoundRect(bx, fy, bw, fh, 8 * s, 1.0f, pal.controlBorder);
            canvas_.DrawTextCentered(bx + bw * 0.5f, fy + fh * 0.5f + 5 * s, label, 12.5f * s, pal.text, false);
            AddRow(hit, bx, fy, bw, fh);
        };
        const float bw2 = 132 * s, bw3 = 92 * s, gap = 10 * s;
        const float total = bw2 + bw3 + gap;
        float bx = px + (pw - total) * 0.5f;
        footerBtn(bx, bw2, "About", Hit::RowAbout); bx += bw2 + gap;
        footerBtn(bx, bw3, "Close", Hit::SettingsClose);
    }

    return true;
}

bool Overlay::HitCenter(Hit h, float* cx, float* cy) const {
    for (const auto& r : rows_) {
        if (r.hit == h) {
            if (cx) *cx = r.x + r.w * 0.5f;
            if (cy) *cy = r.y + r.h * 0.5f;
            return true;
        }
    }
    return false;
}

bool Overlay::RectOf(Hit h, float* x, float* y, float* w, float* hh) const {
    for (const auto& r : rows_) {
        if (r.hit == h) {
            if (x) *x = r.x;
            if (y) *y = r.y;
            if (w) *w = r.w;
            if (hh) *hh = r.h;
            return true;
        }
    }
    return false;
}

Hit Overlay::Test(float x, float y) const {
    // topmost first (last added wins)
    for (auto it = rows_.rbegin(); it != rows_.rend(); ++it) {
        if (InRect(x, y, it->x, it->y, it->w, it->h)) return it->hit;
    }
    return Hit::None;
}

} // namespace svui
