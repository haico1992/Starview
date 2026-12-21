// ============================================================================
// ui_canvas.h — Phase 3: CPU compositing canvas + FreeType text for the UI layer
// ----------------------------------------------------------------------------
// The UI overlay (info bar, window controls, settings panel) is composed on a
// straight-alpha RGBA8888 canvas and uploaded as a single texture, drawn over
// the image with straight-alpha blending. The overlay only re-renders when it
// changes (hover, resize, settings), so CPU compositing costs nothing per frame.
// ============================================================================
#pragma once
#include <cstdint>
#include <string>
#include <vector>

namespace svui {

struct Color {
    uint8_t r = 0, g = 0, b = 0, a = 255;
};

inline Color Rgb(uint32_t rgb, uint8_t a = 255) {
    return Color{static_cast<uint8_t>(rgb >> 16), static_cast<uint8_t>(rgb >> 8),
                 static_cast<uint8_t>(rgb), a};
}
inline Color WithAlpha(Color c, uint8_t a) { c.a = a; return c; }
inline Color Mix(Color a, Color b, float t)  // straight-alpha aware mix, a=base
{
    const float ta = a.a / 255.0f, tb = b.a / 255.0f;
    const float oa = tb + ta * (1.0f - tb);
    if (oa < 1e-5f) return Color{0, 0, 0, 0};
    auto ch = [&](uint8_t ca, uint8_t cb) {
        const float v = (cb * tb + ca * ta * (1.0f - tb)) / oa;
        return static_cast<uint8_t>(v < 0 ? 0 : (v > 255 ? 255 : v + 0.5f));
    };
    return Color{ch(a.r, b.r), ch(a.g, b.g), ch(a.b, b.b),
                 static_cast<uint8_t>(oa * 255.0f + 0.5f)};
}

class Canvas {
public:
    void Resize(int w, int h);
    int Width() const { return w_; }
    int Height() const { return h_; }
    const uint8_t* Pixels() const { return px_.data(); }
    void Clear(Color c = Color{0, 0, 0, 0});

    // --- shapes (all coordinates in canvas pixels) -------------------------
    void FillRect(float x, float y, float w, float h, Color c);
    void FillRoundRect(float x, float y, float w, float h, float radius, Color c);
    void StrokeRoundRect(float x, float y, float w, float h, float radius,
                         float thickness, Color c);
    void Line(float x0, float y0, float x1, float y1, float thickness, Color c);
    void FillCircle(float cx, float cy, float r, Color c);

    // --- text (FreeType; pixel sizes) -------------------------------------
    float TextWidth(const std::string& utf8, float px, bool bold = false);
    float TextAscent(float px, bool bold = false);
    float TextLineHeight(float px, bool bold = false);
    void DrawText(float x, float baselineY, const std::string& utf8, float px,
                  Color c, bool bold = false);
    float DrawTextCentered(float cx, float baselineY, const std::string& utf8,
                           float px, Color c, bool bold = false);
    float DrawTextRight(float rightX, float baselineY, const std::string& utf8,
                        float px, Color c, bool bold = false);

private:
    void BlendPixel(int x, int y, Color c, float coverage);
    void FillSdf(float x, float y, float w, float h, float radius, float thickness,
                 bool stroke, Color c);

    int w_ = 0, h_ = 0;
    std::vector<uint8_t> px_;
};

} // namespace svui
