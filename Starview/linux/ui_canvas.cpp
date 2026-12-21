// ============================================================================
// ui_canvas.cpp — rasteriser + FreeType text
// ============================================================================
#include "ui_canvas.h"

#include <ft2build.h>
#include FT_FREETYPE_H

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <map>

namespace svui {

namespace {

constexpr float kPi = 3.14159265358979f;

// --- tiny FreeType wrapper --------------------------------------------------
struct FontFace {
    FT_Face face = nullptr;
    int px = 0;
};
struct GlyphKey {
    uint32_t cp;
    int px;
    bool bold;
    bool operator<(const GlyphKey& o) const {
        if (cp != o.cp) return cp < o.cp;
        if (px != o.px) return px < o.px;
        return bold < o.bold;
    }
};
struct Glyph {
    int w = 0, h = 0, bearingX = 0, bearingY = 0;
    float advance = 0;
    std::vector<uint8_t> bmp; // 8-bit coverage
};

struct FontStore {
    FT_Library lib = nullptr;
    std::map<bool, FontFace> faces; // bold -> face at requested px (re-set per px)
    std::map<GlyphKey, Glyph> glyphs;

    static FontStore& Get() {
        static FontStore s;
        if (!s.lib) {
            if (FT_Init_FreeType(&s.lib) != 0) s.lib = nullptr;
        }
        return s;
    }

    FT_Face FaceAt(bool bold) {
        if (!lib) return nullptr;
        auto it = faces.find(bold);
        if (it == faces.end()) {
            // Fontconfig's default sans resolves to the desktop font; fall back
            // to DejaVu if fontconfig is unavailable.
            const char* path = bold ? "/usr/share/fonts/noto/NotoSans-Bold.ttf"
                                    : "/usr/share/fonts/noto/NotoSans-Regular.ttf";
            FT_Face f = nullptr;
            if (FT_New_Face(lib, path, 0, &f) != 0) {
                path = bold ? "/usr/share/fonts/TTF/DejaVuSans-Bold.ttf"
                            : "/usr/share/fonts/TTF/DejaVuSans.ttf";
                if (FT_New_Face(lib, path, 0, &f) != 0) return nullptr;
            }
            it = faces.emplace(bold, FontFace{f, 0}).first;
        }
        return it->second.face;
    }
};

Glyph& GetGlyph(uint32_t cp, int px, bool bold) {
    FontStore& fs = FontStore::Get();
    const GlyphKey key{cp, px, bold};
    auto it = fs.glyphs.find(key);
    if (it != fs.glyphs.end()) return it->second;

    Glyph g;
    FT_Face face = fs.FaceAt(bold);
    if (face) {
        if (fs.faces[bold].px != px) {
            FT_Set_Pixel_Sizes(face, 0, static_cast<FT_UInt>(px));
            fs.faces[bold].px = px;
        }
        if (FT_Load_Char(face, cp, FT_LOAD_RENDER | FT_LOAD_TARGET_NORMAL) == 0) {
            FT_GlyphSlot slot = face->glyph;
            const FT_Bitmap& bm = slot->bitmap;
            g.w = static_cast<int>(bm.width);
            g.h = static_cast<int>(bm.rows);
            g.bearingX = slot->bitmap_left;
            g.bearingY = slot->bitmap_top;
            g.advance = static_cast<float>(slot->advance.x) / 64.0f;
            if (g.w > 0 && g.h > 0 && bm.buffer) {
                g.bmp.assign(static_cast<size_t>(g.w) * g.h, 0);
                const int pitch = bm.pitch;
                if (bm.pixel_mode == FT_PIXEL_MODE_GRAY && pitch > 0) {
                    for (int y = 0; y < g.h; ++y)
                        std::memcpy(g.bmp.data() + static_cast<size_t>(y) * g.w,
                                    bm.buffer + static_cast<size_t>(y) * pitch,
                                    static_cast<size_t>(g.w));
                } else if (bm.pixel_mode == FT_PIXEL_MODE_MONO) {
                    // 1-bit rows, MSB first
                    const int rowBytes = (g.w + 7) / 8;
                    for (int y = 0; y < g.h; ++y) {
                        const uint8_t* row = bm.buffer + y * pitch;
                        for (int x = 0; x < g.w; ++x)
                            g.bmp[static_cast<size_t>(y) * g.w + x] =
                                (row[x >> 3] >> (7 - (x & 7))) & 1 ? 255 : 0;
                    }
                    (void)rowBytes;
                } else if (bm.pixel_mode == FT_PIXEL_MODE_GRAY && pitch < 0) {
                    for (int y = 0; y < g.h; ++y) {
                        const uint8_t* row = bm.buffer +
                            static_cast<long>(g.h - 1 - y) * pitch;
                        std::memcpy(g.bmp.data() + static_cast<size_t>(y) * g.w,
                                    row, static_cast<size_t>(g.w));
                    }
                }
            }
        }
    }
    return fs.glyphs.emplace(key, std::move(g)).first->second;
}

std::vector<uint32_t> DecodeUtf8(const std::string& s) {
    std::vector<uint32_t> out;
    for (size_t i = 0; i < s.size();) {
        const unsigned char c = static_cast<unsigned char>(s[i]);
        uint32_t cp = '?';
        size_t n = 1;
        if (c < 0x80) { cp = c; n = 1; }
        else if ((c & 0xE0) == 0xC0 && i + 1 < s.size()) {
            cp = ((c & 0x1F) << 6) | (static_cast<unsigned char>(s[i + 1]) & 0x3F); n = 2;
        } else if ((c & 0xF0) == 0xE0 && i + 2 < s.size()) {
            cp = ((c & 0x0F) << 12) |
                 ((static_cast<unsigned char>(s[i + 1]) & 0x3F) << 6) |
                 (static_cast<unsigned char>(s[i + 2]) & 0x3F);
            n = 3;
        } else if ((c & 0xF8) == 0xF0 && i + 3 < s.size()) {
            cp = ((c & 0x07) << 18) |
                 ((static_cast<unsigned char>(s[i + 1]) & 0x3F) << 12) |
                 ((static_cast<unsigned char>(s[i + 2]) & 0x3F) << 6) |
                 (static_cast<unsigned char>(s[i + 3]) & 0x3F);
            n = 4;
        }
        out.push_back(cp);
        i += n;
    }
    return out;
}

float SdRoundRect(float px, float py, float cx, float cy, float hw, float hh, float r) {
    const float qx = std::fabs(px - cx) - hw + r;
    const float qy = std::fabs(py - cy) - hh + r;
    const float ax = std::max(qx, 0.0f), ay = std::max(qy, 0.0f);
    return std::sqrt(ax * ax + ay * ay) + std::min(std::max(qx, qy), 0.0f) - r;
}

} // namespace

void Canvas::Resize(int w, int h) {
    w_ = std::max(0, w);
    h_ = std::max(0, h);
    px_.assign(static_cast<size_t>(w_) * h_ * 4, 0);
}

void Canvas::Clear(Color c) {
    for (size_t i = 0; i + 3 < px_.size(); i += 4) {
        px_[i] = c.r; px_[i + 1] = c.g; px_[i + 2] = c.b; px_[i + 3] = c.a;
    }
}

void Canvas::BlendPixel(int x, int y, Color c, float coverage) {
    if (x < 0 || y < 0 || x >= w_ || y >= h_) return;
    const float sa = (c.a / 255.0f) * coverage;
    if (sa <= 0.0f) return;
    uint8_t* p = &px_[(static_cast<size_t>(y) * w_ + x) * 4];
    const float da = p[3] / 255.0f;
    const float oa = sa + da * (1.0f - sa);
    auto mixc = [&](uint8_t sc, uint8_t dc) {
        const float v = (sc * sa + dc * da * (1.0f - sa)) / (oa > 1e-5f ? oa : 1.0f);
        return static_cast<uint8_t>(v < 0 ? 0 : (v > 255 ? 255 : v + 0.5f));
    };
    p[0] = mixc(c.r, p[0]);
    p[1] = mixc(c.g, p[1]);
    p[2] = mixc(c.b, p[2]);
    p[3] = static_cast<uint8_t>(oa * 255.0f + 0.5f);
}

void Canvas::FillSdf(float x, float y, float w, float h, float radius, float thickness,
                     bool stroke, Color c) {
    if (w <= 0 || h <= 0) return;
    const float x0 = std::floor(x) - 1, y0 = std::floor(y) - 1;
    const float x1 = std::ceil(x + w) + 1, y1 = std::ceil(y + h) + 1;
    const float cx = x + w * 0.5f, cy = y + h * 0.5f;
    const float hw = w * 0.5f, hh = h * 0.5f;
    const float r = std::min(radius, std::min(hw, hh));
    const int ix0 = std::max(0, static_cast<int>(x0));
    const int iy0 = std::max(0, static_cast<int>(y0));
    const int ix1 = std::min(w_ - 1, static_cast<int>(x1));
    const int iy1 = std::min(h_ - 1, static_cast<int>(y1));
    for (int py = iy0; py <= iy1; ++py) {
        for (int px = ix0; px <= ix1; ++px) {
            const float d = SdRoundRect(px + 0.5f, py + 0.5f, cx, cy, hw, hh, r);
            // Signed distance -> 1px-wide anti-aliased coverage. For a stroke the
            // band is centred on the boundary (+0.5px offset keeps odd widths
            // crisp); for a fill the interior is d < 0.
            const float ad = std::fabs(d);
            float cov = stroke ? std::clamp(0.5f + thickness * 0.5f - ad, 0.0f, 1.0f)
                               : std::clamp(0.5f - d, 0.0f, 1.0f);
            if (cov > 0.0f) BlendPixel(px, py, c, cov);
        }
    }
}

void Canvas::FillRect(float x, float y, float w, float h, Color c) {
    FillSdf(x, y, w, h, 0.0f, 0.0f, false, c);
}

void Canvas::FillRoundRect(float x, float y, float w, float h, float radius, Color c) {
    FillSdf(x, y, w, h, radius, 0.0f, false, c);
}

void Canvas::StrokeRoundRect(float x, float y, float w, float h, float radius,
                             float thickness, Color c) {
    FillSdf(x, y, w, h, radius, thickness, true, c);
}

void Canvas::Line(float x0, float y0, float x1, float y1, float thickness, Color c) {
    // Capsule SDF: distance to the segment minus half thickness.
    const float dx = x1 - x0, dy = y1 - y0;
    const float len2 = dx * dx + dy * dy;
    if (len2 < 1e-6f) return;
    const float half = thickness * 0.5f;
    const int minX = std::max(0, (int)std::floor(std::min(x0, x1) - half - 1));
    const int maxX = std::min(w_ - 1, (int)std::ceil(std::max(x0, x1) + half + 1));
    const int minY = std::max(0, (int)std::floor(std::min(y0, y1) - half - 1));
    const int maxY = std::min(h_ - 1, (int)std::ceil(std::max(y0, y1) + half + 1));
    for (int py = minY; py <= maxY; ++py) {
        for (int px = minX; px <= maxX; ++px) {
            const float qx = px + 0.5f - x0, qy = py + 0.5f - y0;
            const float tpar = std::clamp((qx * dx + qy * dy) / len2, 0.0f, 1.0f);
            const float ex = qx - dx * tpar, ey = qy - dy * tpar;
            const float d = std::sqrt(ex * ex + ey * ey) - half;
            const float cov = std::clamp(0.5f - d, 0.0f, 1.0f);
            if (cov > 0.0f) BlendPixel(px, py, c, cov);
        }
    }
}

void Canvas::FillCircle(float cx, float cy, float r, Color c) {
    const int x0 = std::max(0, (int)std::floor(cx - r - 1));
    const int y0 = std::max(0, (int)std::floor(cy - r - 1));
    const int x1 = std::min(w_ - 1, (int)std::ceil(cx + r + 1));
    const int y1 = std::min(h_ - 1, (int)std::ceil(cy + r + 1));
    for (int py = y0; py <= y1; ++py) {
        for (int px = x0; px <= x1; ++px) {
            const float dx = px + 0.5f - cx, dy = py + 0.5f - cy;
            const float d = std::sqrt(dx * dx + dy * dy) - r;
            const float cov = std::clamp(0.5f - d, 0.0f, 1.0f);
            if (cov > 0.0f) BlendPixel(px, py, c, cov);
        }
    }
}

// --- text -------------------------------------------------------------------

float Canvas::TextLineHeight(float px, bool bold) {
    FontStore& fs = FontStore::Get();
    FT_Face f = fs.FaceAt(bold);
    if (!f) return px * 1.3f;
    return px * 1.32f;
}

float Canvas::TextAscent(float px, bool bold) {
    FontStore& fs = FontStore::Get();
    FT_Face f = fs.FaceAt(bold);
    if (!f) return px;
    return px * 0.80f;
}

float Canvas::TextWidth(const std::string& utf8, float px, bool bold) {
    const int pxi = std::max(1, static_cast<int>(px + 0.5f));
    float w = 0;
    for (uint32_t cp : DecodeUtf8(utf8)) w += GetGlyph(cp, pxi, bold).advance;
    return w;
}

void Canvas::DrawText(float x, float baselineY, const std::string& utf8, float px,
                      Color c, bool bold) {
    const int pxi = std::max(1, static_cast<int>(px + 0.5f));
    float penX = x;
    for (uint32_t cp : DecodeUtf8(utf8)) {
        Glyph& g = GetGlyph(cp, pxi, bold);
        if (g.w > 0 && g.h > 0) {
            const int gx = static_cast<int>(std::lround(penX + g.bearingX));
            const int gy = static_cast<int>(std::lround(baselineY - g.bearingY));
            for (int y = 0; y < g.h; ++y) {
                for (int xx = 0; xx < g.w; ++xx) {
                    const uint8_t a = g.bmp[static_cast<size_t>(y) * g.w + xx];
                    if (a) BlendPixel(gx + xx, gy + y, c, a / 255.0f);
                }
            }
        }
        penX += g.advance;
    }
}

float Canvas::DrawTextCentered(float cx, float baselineY, const std::string& utf8,
                               float px, Color c, bool bold) {
    const float w = TextWidth(utf8, px, bold);
    DrawText(cx - w * 0.5f, baselineY, utf8, px, c, bold);
    return w;
}

float Canvas::DrawTextRight(float rightX, float baselineY, const std::string& utf8,
                            float px, Color c, bool bold) {
    const float w = TextWidth(utf8, px, bold);
    DrawText(rightX - w, baselineY, utf8, px, c, bold);
    return w;
}

} // namespace svui
