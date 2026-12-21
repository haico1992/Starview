// ============================================================================
// gpu_presenter.cpp — SDL_GPU presentation: SDR / HDR extended-linear swapchain
// ============================================================================
#include "gpu_presenter.h"

#include "gpu_select.h"

#include "ColorMath.h"
#include "ImageTypes.h"

#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <filesystem>
#include <chrono>
#include <cstdio>
#include <cstring>
#include <fstream>
#include <vector>

#ifndef SV_SHADER_DIR
#define SV_SHADER_DIR "shaders"
#endif

namespace svgpu {

namespace {

std::vector<uint8_t> LoadSpv(const char* name) {
    // Look for the compiled shaders next to the executable first (packaged /
    // portable layout), then fall back to the build-tree path baked in at
    // configure time (running straight out of out/build/<preset>).
    std::vector<std::string> candidates;
    if (const char* base = SDL_GetBasePath()) {
        // Portable layout: shaders/ next to the executable.
        candidates.push_back(std::string(base) + "shaders/" + name);
        candidates.push_back(std::string(base) + name);
    }
    // Installed layout (Arch package): ${DATADIR}/starview/shaders, found
    // from the executable's own prefix (/usr/bin/ -> /usr/share/...).
    if (const char* base = SDL_GetBasePath()) {
        std::string b(base);
        // /usr/bin/ -> /usr/share/starview/shaders/
        const std::string tail = "/bin/";
        if (b.size() > tail.size() &&
            b.compare(b.size() - tail.size(), tail.size(), tail) == 0) {
            std::string prefix = b.substr(0, b.size() - tail.size());
            candidates.push_back(prefix + "/share/starview/shaders/" + name);
        }
    }
    candidates.push_back(std::string("/usr/share/starview/shaders/") + name);
    candidates.push_back(std::string(SV_SHADER_DIR) + "/" + name);
    for (const auto& path : candidates) {
        std::ifstream f(path, std::ios::binary);
        if (!f) continue;
        return std::vector<uint8_t>((std::istreambuf_iterator<char>(f)),
                                   std::istreambuf_iterator<char>());
    }
    std::fprintf(stderr, "gpu_presenter: cannot open shader %s (tried %s)\n",
                 name, candidates.empty() ? "?" : candidates.front().c_str());
    return {};
}

SDL_GPUShader* MakeShader(SDL_GPUDevice* dev, const char* spvName,
                          SDL_GPUShaderStage stage, uint32_t numSamplers,
                          uint32_t numUniforms) {
    std::vector<uint8_t> code = LoadSpv(spvName);
    if (code.empty()) return nullptr;
    SDL_GPUShaderCreateInfo info{};
    info.code_size = code.size();
    info.code = code.data();
    info.entrypoint = "main";
    info.format = SDL_GPU_SHADERFORMAT_SPIRV;
    info.stage = stage;
    info.num_samplers = numSamplers;
    info.num_uniform_buffers = numUniforms;
    return SDL_CreateGPUShader(dev, &info);
}

struct QuadVertex {
    float x, y, u, v;
};

// ---------------------------------------------------------------------------
// HDR display metadata.
//
// The authoritative numbers come from KWin: its per-output SDR white and peak
// luminance (what the compositor actually drives the panel with, including the
// user's HDR brightness settings). SDL's Wayland properties are unreliable on
// some setups (SDR_white_level 3.8 -> 304 nits while KWin runs SDR white at
// 1000 nits with a 1015-nit peak, which made the gain map boost highlights by
// 3.3x that the panel cannot show).
//
// Fallback order: KWin (kscreen-doctor) -> SDL window properties.
// ---------------------------------------------------------------------------

struct HdrDisplayInfo {
    float sdrWhiteNits = 203.0f; // luminance that maps to SDR white (1.0)
    float peakNits = 1000.0f;    // peak panel luminance
    // Displayable range in SDR-white units (1.0 == the display's SDR reference
    // white). KWin anchors an ext_linear surface's reference white to the
    // output's, so 1.0 already lands on SDR white; the shaders clamp the
    // composed HDR value to [minScRgb, maxScRgb] = [minLum/white, peak/white].
    float minScRgb = 0.0f;
    float maxScRgb = 1.0f;
    bool fromKWin = false;
};

struct KWinOutput {
    std::string name;
    int gx = 0, gy = 0, gw = 0, gh = 0; // logical geometry
    bool hasGeometry = false;
    bool hdr = false;
    float sdrNits = 0.0f;  // "SDR brightness: N nits"
    float peakNits = 0.0f; // "Peak brightness: N nits[, overridden with: M nits]"
    float minNits = 0.0f;  // "Min brightness: N nits"
};

// Strip ANSI SGR escape sequences (kscreen-doctor colourises its output).
// ESC [ <params> <final-letter>  -> removed entirely.
std::string StripAnsi(const std::string& in) {
    std::string out;
    out.reserve(in.size());
    for (size_t i = 0; i < in.size(); ++i) {
        if (in[i] == 0x1b) {
            if (i + 1 < in.size() && in[i + 1] == '[') {
                i += 2;
                // parameters are 0x30-0x3f, intermediates 0x20-0x2f; the final
                // byte (0x40-0x7e) is left to the loop's ++i to skip.
                while (i < in.size() && in[i] >= 0x20 && in[i] <= 0x3f) ++i;
            } else if (i + 1 < in.size()) {
                ++i; // two-char escape: leave the second byte to the loop's ++i
            }
            continue;
        }
        out.push_back(in[i]);
    }
    return out;
}

// Parse `kscreen-doctor -o` output. Returns an empty vector when kscreen-doctor
// is unavailable (non-KDE session, PATH missing, ...).
std::vector<KWinOutput> QueryKWinOutputs() {
    std::vector<KWinOutput> out;
    FILE* pipe = popen("kscreen-doctor -o 2>/dev/null", "r");
    if (!pipe) return out;
    char buf[1024];
    KWinOutput cur;
    bool inOutput = false;
    auto flush = [&]() {
        if (inOutput) out.push_back(cur);
        cur = KWinOutput{};
        inOutput = false;
    };
    while (fgets(buf, sizeof buf, pipe)) {
        std::string line = StripAnsi(buf);
        // trim leading whitespace for the key checks, keep original for values
        size_t b = line.find_first_not_of(" \t");
        if (b == std::string::npos) continue;
        std::string s = line.substr(b);
        if (s.rfind("Output:", 0) == 0) {
            flush();
            inOutput = true;
            // "Output: <index> <connector-name> <uuid>"
            char idx[32] = {}, name[128] = {};
            if (sscanf(s.c_str(), "Output: %31s %127s", idx, name) == 2)
                cur.name = name;
        } else if (inOutput && s.rfind("Geometry:", 0) == 0) {
            int x = 0, y = 0, w = 0, h = 0;
            if (sscanf(s.c_str(), "Geometry: %d,%d %dx%d", &x, &y, &w, &h) == 4) {
                cur.gx = x; cur.gy = y; cur.gw = w; cur.gh = h;
                cur.hasGeometry = true;
            }
        } else if (inOutput && s.rfind("HDR:", 0) == 0) {
            cur.hdr = s.find("enabled") != std::string::npos;
        } else if (inOutput && s.rfind("SDR brightness:", 0) == 0) {
            float v = 0.0f;
            if (sscanf(s.c_str(), "SDR brightness: %f", &v) == 1 && v > 0.0f)
                cur.sdrNits = v;
        } else if (inOutput && s.rfind("Min brightness:", 0) == 0) {
            float v = 0.0f;
            if (sscanf(s.c_str(), "Min brightness: %f", &v) == 1 && v >= 0.0f)
                cur.minNits = v;
        } else if (inOutput && s.rfind("Peak brightness:", 0) == 0) {
            // "Peak brightness: 1015 nits, overridden with: 1000 nits"
            float v = 0.0f;
            if (sscanf(s.c_str(), "Peak brightness: %f", &v) == 1 && v > 0.0f)
                cur.peakNits = v;
            const size_t ov = s.find("overridden with:");
            if (ov != std::string::npos) {
                float v2 = 0.0f;
                if (sscanf(s.c_str() + ov, "overridden with: %f", &v2) == 1 && v2 > 0.0f)
                    cur.peakNits = v2;
            }
        }
    }
    flush();
    pclose(pipe);
    return out;
}

// Match an SDL display (logical bounds) to a KWin output (logical geometry).
const KWinOutput* MatchKWinOutput(const std::vector<KWinOutput>& outs,
                                  const SDL_Rect& bounds) {
    for (const auto& o : outs) {
        if (!o.hasGeometry) continue;
        if (o.gx == bounds.x && o.gy == bounds.y &&
            o.gw == bounds.w && o.gh == bounds.h)
            return &o;
    }
    return nullptr;
}

// Read SDR white / peak luminance for the display `window` is on.
// Cached per SDL display id + bounds: spawning kscreen-doctor takes ~20 ms,
// far too slow to run on every present. The cache is dropped when the window
// moves to another display or the display mode changes.
static SDL_DisplayID g_hdrCacheDid = 0;
static SDL_Rect g_hdrCacheBounds{};
static HdrDisplayInfo g_hdrCacheInfo;
static bool g_hdrCacheValid = false;

// Drop the cached display metadata (call on HDR state / display changes).
void InvalidateHdrDisplayCache() { g_hdrCacheValid = false; }

HdrDisplayInfo QueryHdrDisplayInfo(SDL_Window* window) {
    HdrDisplayInfo info;
    const SDL_PropertiesID wp = SDL_GetWindowProperties(window);

    SDL_DisplayID did = SDL_GetDisplayForWindow(window);
    SDL_Rect bounds{};
    const bool haveBounds = did && SDL_GetDisplayBounds(did, &bounds);
    if (haveBounds && g_hdrCacheValid && did == g_hdrCacheDid &&
        bounds.x == g_hdrCacheBounds.x && bounds.y == g_hdrCacheBounds.y &&
        bounds.w == g_hdrCacheBounds.w && bounds.h == g_hdrCacheBounds.h) {
        return g_hdrCacheInfo;
    }

    // --- SDL window properties (authoritative) -----------------------------
    // On Wayland SDL computes these from the compositor's preferred image
    // description: SDR_white_level is in scRGB units (1.0 == 80 nits) and
    // already accounts for the display brightness setting; HDR_headroom is the
    // peak/SDR-white ratio the swapchain can actually present.
    const float wl = SDL_GetFloatProperty(wp, SDL_PROP_WINDOW_SDR_WHITE_LEVEL_FLOAT, 0.0f);
    const float headroom = SDL_GetFloatProperty(wp, SDL_PROP_WINDOW_HDR_HEADROOM_FLOAT, 0.0f);
    const bool sdlValid = wl > 0.0f;

    if (sdlValid) {
        info.sdrWhiteNits = wl * 80.0f;   // SDR white in nits (wl = 1.0 -> 80)
        info.peakNits = info.sdrWhiteNits * ((headroom > 0.0f) ? headroom : 1.0f);
        info.minScRgb = 0.0f;
        info.maxScRgb = (headroom > 0.0f) ? headroom : 1.0f;
    }

    // --- KWin (used when SDL reports nothing usable) ------------------------
    if (!sdlValid && haveBounds) {
        const auto outs = QueryKWinOutputs();
        if (const KWinOutput* o = MatchKWinOutput(outs, bounds)) {
            if (o->sdrNits > 0.0f) info.sdrWhiteNits = o->sdrNits;
            if (o->peakNits > 0.0f)
                info.peakNits = std::max(o->peakNits, info.sdrWhiteNits);
            else
                info.peakNits = info.sdrWhiteNits;
            info.maxScRgb = std::max(1.0f, info.peakNits / info.sdrWhiteNits);
            info.minScRgb = 0.0f;
            info.fromKWin = true;
        }
    }

    if (haveBounds) {
        g_hdrCacheDid = did;
        g_hdrCacheBounds = bounds;
        g_hdrCacheInfo = info;
        g_hdrCacheValid = true;
    }
    return info;
}

// Compatibility helpers used by the PQ path: SDL white level unless KWin
// provided an SDR white luminance.
float SdrWhiteNits(SDL_Window* window, const HdrDisplayInfo& info) {
    (void)window;
    return info.sdrWhiteNits > 0.0f ? info.sdrWhiteNits : 203.0f;
}

} // namespace

bool Presenter::Init(SDL_Window* window, bool debug) {
    window_ = window;
    if (!CreateDeviceAndClaim(debug)) return false;


    // Request HDR on the window; the compositor reports the final state.
    SDL_PropertiesID wprops = SDL_GetWindowProperties(window_);
    SDL_SetBooleanProperty(wprops, SDL_PROP_WINDOW_HDR_ENABLED_BOOLEAN, true);
    hdrAvailable_ = SDL_WindowSupportsGPUSwapchainComposition(
                        device_, window_, SDL_GPU_SWAPCHAINCOMPOSITION_HDR10_ST2084) &&
                    SDL_GetBooleanProperty(wprops, SDL_PROP_WINDOW_HDR_ENABLED_BOOLEAN, false);

    if (!ApplyComposition(false)) return false;


    SDL_GPUSamplerCreateInfo samp{};
    samp.min_filter = SDL_GPU_FILTER_LINEAR;
    samp.mag_filter = SDL_GPU_FILTER_LINEAR;
    samp.address_mode_u = SDL_GPU_SAMPLERADDRESSMODE_CLAMP_TO_EDGE;
    samp.address_mode_v = SDL_GPU_SAMPLERADDRESSMODE_CLAMP_TO_EDGE;
    samp.address_mode_w = SDL_GPU_SAMPLERADDRESSMODE_CLAMP_TO_EDGE;
    sampler_ = SDL_CreateGPUSampler(device_, &samp);
    if (!sampler_) return false;

    SDL_GPUBufferCreateInfo vb{};
    vb.usage = SDL_GPU_BUFFERUSAGE_VERTEX;
    vb.size = sizeof(QuadVertex) * 6;
    vertexBuffer_ = SDL_CreateGPUBuffer(device_, &vb);
    if (!vertexBuffer_) return false;

    SDL_GPUBufferCreateInfo uvb{};
    uvb.usage = SDL_GPU_BUFFERUSAGE_VERTEX;
    uvb.size = sizeof(QuadVertex) * 6;
    uiVertexBuffer_ = SDL_CreateGPUBuffer(device_, &uvb);
    if (!uiVertexBuffer_) return false;

    // second image quad: A/B gain-map split (left = plain JPEG base)
    SDL_GPUBufferCreateInfo svb{};
    svb.usage = SDL_GPU_BUFFERUSAGE_VERTEX;
    svb.size = sizeof(QuadVertex) * 6;
    splitVertexBuffer_ = SDL_CreateGPUBuffer(device_, &svb);
    if (!splitVertexBuffer_) return false;

    initialised_ = true;
    return true;
}

bool Presenter::CreateDeviceAndClaim(bool debug) {
    svgpu::ApplyGpuPreferenceFromSettings();
    device_ = SDL_CreateGPUDevice(SDL_GPU_SHADERFORMAT_SPIRV, debug, nullptr);
    if (!device_) {
        std::fprintf(stderr, "gpu_presenter: SDL_CreateGPUDevice failed: %s\n", SDL_GetError());
        return false;
    }
    if (!SDL_ClaimWindowForGPUDevice(device_, window_)) {
        std::fprintf(stderr, "gpu_presenter: claim window failed: %s\n", SDL_GetError());
        SDL_DestroyGPUDevice(device_);
        device_ = nullptr;
        return false;
    }
    return true;
}

bool Presenter::ApplyComposition(bool hdr) {
    // HDR10 (PQ) rather than EXTENDED_LINEAR: Mesa/SDL create the ext_linear
    // surface without set_luminances, so its default reference white equals its
    // max and everything above SDR white is clamped away. The PQ swapchain
    // carries real luminance above SDR white.
    SDL_GPUSwapchainComposition comp =
        hdr ? SDL_GPU_SWAPCHAINCOMPOSITION_HDR10_ST2084
            : SDL_GPU_SWAPCHAINCOMPOSITION_SDR;
    if (!SDL_SetGPUSwapchainParameters(device_, window_, comp, SDL_GPU_PRESENTMODE_VSYNC)) {
        std::fprintf(stderr, "gpu_presenter: swapchain composition failed: %s\n", SDL_GetError());
        if (hdr) return false;
    }
    targetFormat_ = SDL_GetGPUSwapchainTextureFormat(device_, window_);
    hdrActive_ = hdr;
    for (auto& p : pipelines_) {
        if (p) { SDL_ReleaseGPUGraphicsPipeline(device_, p); p = nullptr; }
    }
    for (auto& p : uiPipe_) {
        if (p) { SDL_ReleaseGPUGraphicsPipeline(device_, p); p = nullptr; }
    }
    cachedPipe_ = nullptr;
    cachedTarget_ = SDL_GPU_TEXTUREFORMAT_INVALID;
    return true;
}

void Presenter::OnHdrStateChanged() {
    if (!device_) return;
    InvalidateHdrDisplayCache();
    SDL_PropertiesID wprops = SDL_GetWindowProperties(window_);
    hdrAvailable_ = SDL_WindowSupportsGPUSwapchainComposition(
                        device_, window_, SDL_GPU_SWAPCHAINCOMPOSITION_HDR10_ST2084) &&
                    SDL_GetBooleanProperty(wprops, SDL_PROP_WINDOW_HDR_ENABLED_BOOLEAN, false);
}

bool Presenter::CreatePipeline(Kind kind, SDL_GPUTextureFormat targetFormat) {
    SDL_GPUShader* vs = MakeShader(device_, "quad.vert.spv", SDL_GPU_SHADERSTAGE_VERTEX, 0, 0);
    if (!vs) return false;
    SDL_GPUShader* fs = nullptr;
    switch (kind) {
        case Kind::Sdr:
            fs = MakeShader(device_, "blit_sdr.frag.spv", SDL_GPU_SHADERSTAGE_FRAGMENT, 1, 0);
            break;
        case Kind::HdrLinear:
            fs = MakeShader(device_, "hdr_linear.frag.spv", SDL_GPU_SHADERSTAGE_FRAGMENT, 1, 1);
            break;
        case Kind::HdrPq:
            fs = MakeShader(device_, "hdr_pq.frag.spv", SDL_GPU_SHADERSTAGE_FRAGMENT, 1, 1);
            break;
        case Kind::GainMap:
            fs = MakeShader(device_, "hdr_gainmap.frag.spv", SDL_GPU_SHADERSTAGE_FRAGMENT, 2, 1);
            break;
    }
    if (!fs) {
        SDL_ReleaseGPUShader(device_, vs);
        return false;
    }

    SDL_GPUVertexBufferDescription vbDesc{};
    vbDesc.slot = 0;
    vbDesc.pitch = sizeof(QuadVertex);
    vbDesc.input_rate = SDL_GPU_VERTEXINPUTRATE_VERTEX;

    SDL_GPUVertexAttribute attrs[2]{};
    attrs[0].location = 0;
    attrs[0].buffer_slot = 0;
    attrs[0].format = SDL_GPU_VERTEXELEMENTFORMAT_FLOAT2;
    attrs[0].offset = 0;
    attrs[1].location = 1;
    attrs[1].buffer_slot = 0;
    attrs[1].format = SDL_GPU_VERTEXELEMENTFORMAT_FLOAT2;
    attrs[1].offset = sizeof(float) * 2;

    SDL_GPUVertexInputState vis{};
    vis.vertex_buffer_descriptions = &vbDesc;
    vis.num_vertex_buffers = 1;
    vis.vertex_attributes = attrs;
    vis.num_vertex_attributes = 2;

    SDL_GPUColorTargetDescription colorDesc{};
    colorDesc.format = targetFormat;

    SDL_GPUGraphicsPipelineTargetInfo targetInfo{};
    targetInfo.color_target_descriptions = &colorDesc;
    targetInfo.num_color_targets = 1;

    SDL_GPUGraphicsPipelineCreateInfo info{};
    info.vertex_shader = vs;
    info.fragment_shader = fs;
    info.vertex_input_state = vis;
    info.primitive_type = SDL_GPU_PRIMITIVETYPE_TRIANGLELIST;
    info.rasterizer_state.fill_mode = SDL_GPU_FILLMODE_FILL;
    info.rasterizer_state.cull_mode = SDL_GPU_CULLMODE_NONE;
    info.rasterizer_state.front_face = SDL_GPU_FRONTFACE_COUNTER_CLOCKWISE;
    info.multisample_state.sample_count = SDL_GPU_SAMPLECOUNT_1;
    info.target_info = targetInfo;

    SDL_GPUGraphicsPipeline* pipe = SDL_CreateGPUGraphicsPipeline(device_, &info);
    SDL_ReleaseGPUShader(device_, vs);
    SDL_ReleaseGPUShader(device_, fs);
    if (!pipe) {
        std::fprintf(stderr, "gpu_presenter: pipeline creation failed: %s\n", SDL_GetError());
        return false;
    }
    pipelines_[static_cast<int>(kind)] = pipe;
    return true;
}

bool Presenter::CreateTexture(SDL_GPUTextureFormat format, uint32_t w, uint32_t h) {
    ReleaseTexture();
    SDL_GPUTextureCreateInfo info{};
    info.type = SDL_GPU_TEXTURETYPE_2D;
    info.format = format;
    info.usage = SDL_GPU_TEXTUREUSAGE_SAMPLER;
    info.width = w;
    info.height = h;
    info.layer_count_or_depth = 1;
    info.num_levels = 1;
    texture_ = SDL_CreateGPUTexture(device_, &info);
    if (!texture_) return false;
    texW_ = static_cast<int>(w);
    texH_ = static_cast<int>(h);
    texFormat_ = format;
    quadDirty_ = true;
    return true;
}

void Presenter::ReleaseTexture() {
    if (texture_) SDL_ReleaseGPUTexture(device_, texture_);
    texture_ = nullptr;
    texW_ = texH_ = 0;
    texFormat_ = SDL_GPU_TEXTUREFORMAT_INVALID;
}

// Source primaries -> Rec2020 (the HDR10 swapchain's declared primaries).
// Built from the frame's own colour metadata; identity for Rec.2020.
static void BuildGamutTo2020(Starview::ColorPrimaries src, float out[9]) {
    if (src == Starview::ColorPrimaries::Unknown)
        src = Starview::ColorPrimaries::SRGB;
    const ColorMath::ColorMatrix3 toXyz = ColorMath::GetRgbToXyzMatrix(src);
    const ColorMath::ColorMatrix3 fromXyz =
        ColorMath::GetXyzToRgbMatrix(Starview::ColorPrimaries::Rec2020);
    const ColorMath::ColorMatrix3 m =
        ColorMath::MultiplyColorMatrices(fromXyz, toXyz);
    for (int r = 0; r < 3; ++r)
        for (int cc = 0; cc < 3; ++cc)
            out[r * 3 + cc] = m.m[r][cc];
}

void Presenter::ReleaseFadeTexture() {
    if (fadeTexture_) SDL_ReleaseGPUTexture(device_, fadeTexture_);
    fadeTexture_ = nullptr;
    fadeStartMs_ = 0;
    fadeMs_ = 0;
}

void Presenter::ClearPreviewTransition() {
    ReleaseFadeTexture();
    isPreview_ = false;
    layoutW_ = layoutH_ = 0;
}

void Presenter::ReleaseGainTexture() {
    if (gainTexture_) SDL_ReleaseGPUTexture(device_, gainTexture_);
    gainTexture_ = nullptr;
    hasGainMap_ = false;
}

bool Presenter::UploadFrame(const Starview::RawImageFrame& f) {
    if (!initialised_ || !f.pixels || f.width <= 0 || f.height <= 0) return false;
    // EXIF orientation drives the quad's flip/rotation (Windows does this in
    // CompositionEngine's VisualState; here the quad builder applies it).
    if (f.exifOrientation >= 1 && f.exifOrientation <= 8)
        SetExifOrientation(f.exifOrientation);

    SDL_GPUTextureFormat format = SDL_GPU_TEXTUREFORMAT_INVALID;
    Kind kind = Kind::Sdr;
    int bpp = 4;
    switch (f.format) {
        case Starview::PixelFormat::BGRA8888:
        case Starview::PixelFormat::BGRX8888:
            format = SDL_GPU_TEXTUREFORMAT_B8G8R8A8_UNORM;
            kind = Kind::Sdr;
            break;
        case Starview::PixelFormat::RGBA8888:
            format = SDL_GPU_TEXTUREFORMAT_R8G8B8A8_UNORM;
            kind = Kind::Sdr;
            break;
        case Starview::PixelFormat::R16G16B16A16_UNORM:
            format = SDL_GPU_TEXTUREFORMAT_R16G16B16A16_UNORM;
            kind = Kind::HdrPq;
            bpp = 8;
            // Build the source-primaries -> BT.2020 gamut matrix from the
            // frame's own colour metadata. The PQ swapchain surface declares
            // primaries=bt2020 (wp_color_manager set_primaries_named(6)), so
            // the shader must emit BT.2020-encoded values whatever the image's
            // own primaries are (HDR10 is usually BT.2020 -> identity, but
            // Lightroom HDR PNGs declare BT.709 -> 709->2020 conversion).
            // Unknown keeps the historical BT.2020 assumption.
            {
                const Starview::ColorPrimaries src =
                    (f.colorInfo.primaries == Starview::ColorPrimaries::Unknown)
                        ? Starview::ColorPrimaries::Rec2020
                        : f.colorInfo.primaries;
                const ColorMath::ColorMatrix3 toXyz = ColorMath::GetRgbToXyzMatrix(src);
                const ColorMath::ColorMatrix3 fromXyz =
                    ColorMath::GetXyzToRgbMatrix(Starview::ColorPrimaries::Rec2020);
                const ColorMath::ColorMatrix3 m =
                    ColorMath::MultiplyColorMatrices(fromXyz, toXyz);
                for (int r = 0; r < 3; ++r)
                    for (int c = 0; c < 3; ++c)
                        pqGamut_[r * 3 + c] = m.m[r][c];
            }
            break;
        case Starview::PixelFormat::R16G16B16A16_FLOAT:
            format = SDL_GPU_TEXTUREFORMAT_R16G16B16A16_FLOAT;
            kind = Kind::HdrLinear;
            bpp = 8;
            BuildGamutTo2020(f.colorInfo.primaries, linearGamut_);
            break;
        case Starview::PixelFormat::R32G32B32A32_FLOAT:
            format = SDL_GPU_TEXTUREFORMAT_R32G32B32A32_FLOAT;
            kind = Kind::HdrLinear;
            bpp = 16;
            BuildGamutTo2020(f.colorInfo.primaries, linearGamut_);
            break;
        default:
            return false;
    }

    // Keep the currently displayed image as a fade layer so the new frame
    // cross-fades in over it. Two cases:
    //  - a progressive preview is on screen (same on-screen rect, since the
    //    preview was laid out at this frame's dimensions), and
    //  - the frame kind changes from an SDR image to HDR (the HDR upgrade
    //    decode): that is the visible colour transition.
    // The fade layer is drawn through ui.frag, which expects an 8-bit sRGB
    // texture, so only SDR predecessors are faded.
    const bool fromPreview = isPreview_ && texture_ != nullptr;
    const bool sdrToHdr = texture_ != nullptr && frameKind_ == Kind::Sdr &&
                          kind != Kind::Sdr;
    if (fromPreview || sdrToHdr) {
        if (getenv("SV_BOOT_TRACE"))
            std::fprintf(stderr, "[boot-trace] fade start: %u ms %s %dx%d -> frame %dx%d (kind %d->%d)\n",
                         kFadeMs, fromPreview ? "preview" : "sdr->hdr",
                         texW_, texH_, f.width, f.height,
                         static_cast<int>(frameKind_), static_cast<int>(kind));
        ReleaseFadeTexture();
        fadeTexture_ = texture_;
        texture_ = nullptr;
        texW_ = texH_ = 0;
        texFormat_ = SDL_GPU_TEXTUREFORMAT_INVALID;
        fadeStartMs_ = SDL_GetTicks();
        fadeMs_ = kFadeMs;
        isPreview_ = false;
        layoutW_ = layoutH_ = 0;
    }
    if (!texture_ || texFormat_ != format || texW_ != f.width || texH_ != f.height) {
        if (!CreateTexture(format, static_cast<uint32_t>(f.width), static_cast<uint32_t>(f.height)))
            return false;
    }
    isPreview_ = false;
    layoutW_ = layoutH_ = 0;
    frameKind_ = kind;

    // Ultra HDR / ISO 21496-1: compose the gain map over the SDR base at
    // present time. Only 8-bit bases with a 1-channel gain map are supported.
    ReleaseGainTexture();
    if (f.auxLayer && f.auxLayer->pixels &&
        (f.auxLayer->bytesPerPixel == 1 || f.auxLayer->bytesPerPixel == 4) &&
        kind == Kind::Sdr) {
        if (UploadGainTexture(f)) {
            frameKind_ = Kind::GainMap;
            // Base primaries -> BT.2020 from the frame's colour metadata (the
            // Ultra HDR JPEG's ICC may be Rec.2020, P3, or BT.709). Was a
            // hardcoded 709->2020 matrix in the shader, which double-widened
            // Rec.2020-tagged JPEGs (oversaturated reds).
            float gm[9];
            BuildGamutTo2020(f.colorInfo.primaries, gm);
            payload_[24] = gm[0]; payload_[25] = gm[1]; payload_[26] = gm[2]; payload_[27] = 0.0f;
            payload_[28] = gm[3]; payload_[29] = gm[4]; payload_[30] = gm[5]; payload_[31] = 0.0f;
            payload_[32] = gm[6]; payload_[33] = gm[7]; payload_[34] = gm[8]; payload_[35] = 0.0f;
        }
    }

    const uint32_t rowBytes = static_cast<uint32_t>(f.width) * bpp;
    const uint32_t dataBytes = rowBytes * static_cast<uint32_t>(f.height);

    SDL_GPUTransferBufferCreateInfo tbInfo{};
    tbInfo.usage = SDL_GPU_TRANSFERBUFFERUSAGE_UPLOAD;
    tbInfo.size = dataBytes;
    SDL_GPUTransferBuffer* tb = SDL_CreateGPUTransferBuffer(device_, &tbInfo);
    if (!tb) return false;
    uint8_t* map = static_cast<uint8_t*>(SDL_MapGPUTransferBuffer(device_, tb, false));
    if (!map) {
        SDL_ReleaseGPUTransferBuffer(device_, tb);
        return false;
    }
    for (int y = 0; y < f.height; ++y) {
        std::memcpy(map + static_cast<size_t>(y) * rowBytes,
                    f.pixels + static_cast<size_t>(y) * f.stride, rowBytes);
    }
    SDL_UnmapGPUTransferBuffer(device_, tb);

    SDL_GPUCommandBuffer* cmd = SDL_AcquireGPUCommandBuffer(device_);
    if (!cmd) {
        SDL_ReleaseGPUTransferBuffer(device_, tb);
        return false;
    }
    SDL_GPUCopyPass* copy = SDL_BeginGPUCopyPass(cmd);
    SDL_GPUTextureTransferInfo src{};
    src.transfer_buffer = tb;
    src.pixels_per_row = rowBytes / bpp;
    src.rows_per_layer = static_cast<uint32_t>(f.height);
    SDL_GPUTextureRegion dst{};
    dst.texture = texture_;
    dst.w = static_cast<uint32_t>(f.width);
    dst.h = static_cast<uint32_t>(f.height);
    dst.d = 1;
    SDL_UploadToGPUTexture(copy, &src, &dst, false);
    SDL_EndGPUCopyPass(copy);
    SDL_SubmitGPUCommandBuffer(cmd);
    SDL_ReleaseGPUTransferBuffer(device_, tb);
    return true;
}

bool Presenter::UploadBgra(const uint8_t* pixels, int w, int h, int stride,
                           int logicalW, int logicalH, int exifOrientation) {
    if (!initialised_ || !pixels || w <= 0 || h <= 0) return false;
    // Orientation travels with the pixels: apply it in the same call as the
    // texture upload (never from a header peek before the new image exists).
    SetExifOrientation(exifOrientation);
    // Stored as RGBA8 (BGRA->RGBA swizzled below) so both blit_sdr.frag and the
    // crossfade through ui.frag (sRGB->linear->PQ) read the same channel order.
    const SDL_GPUTextureFormat format = SDL_GPU_TEXTUREFORMAT_R8G8B8A8_UNORM;
    if (!texture_ || texFormat_ != format || texW_ != w || texH_ != h) {
        if (!CreateTexture(format, static_cast<uint32_t>(w), static_cast<uint32_t>(h)))
            return false;
    }
    frameKind_ = Kind::Sdr;
    ReleaseGainTexture();
    // A progressive preview is laid out at the final image's dimensions so it
    // occupies exactly the same on-screen rect as the full frame (no resize
    // jump when the decode finishes).
    isPreview_ = (logicalW > 0 && logicalH > 0);
    layoutW_ = isPreview_ ? logicalW : 0;
    layoutH_ = isPreview_ ? logicalH : 0;
    if (getenv("SV_BOOT_TRACE"))
        std::fprintf(stderr, "[boot-trace] preview upload: tex=%dx%d layout=%dx%d at=%u\n",
                     w, h, layoutW_ ? layoutW_ : w, layoutH_ ? layoutH_ : h,
                     SDL_GetTicks());

    const uint32_t rowBytes = static_cast<uint32_t>(w) * 4;
    SDL_GPUTransferBufferCreateInfo tbInfo{};
    tbInfo.usage = SDL_GPU_TRANSFERBUFFERUSAGE_UPLOAD;
    tbInfo.size = rowBytes * static_cast<uint32_t>(h);
    SDL_GPUTransferBuffer* tb = SDL_CreateGPUTransferBuffer(device_, &tbInfo);
    if (!tb) return false;
    uint8_t* map = static_cast<uint8_t*>(SDL_MapGPUTransferBuffer(device_, tb, false));
    if (!map) {
        SDL_ReleaseGPUTransferBuffer(device_, tb);
        return false;
    }
    for (int y = 0; y < h; ++y) {
        const uint8_t* sp = pixels + static_cast<size_t>(y) * stride;
        uint8_t* dp = map + static_cast<size_t>(y) * rowBytes;
        for (int x = 0; x < w; ++x) {
            dp[x * 4 + 0] = sp[x * 4 + 2]; // B -> R
            dp[x * 4 + 1] = sp[x * 4 + 1]; // G
            dp[x * 4 + 2] = sp[x * 4 + 0]; // R -> B
            dp[x * 4 + 3] = sp[x * 4 + 3];
        }
    }
    SDL_UnmapGPUTransferBuffer(device_, tb);

    SDL_GPUCommandBuffer* cmd = SDL_AcquireGPUCommandBuffer(device_);
    if (!cmd) {
        SDL_ReleaseGPUTransferBuffer(device_, tb);
        return false;
    }
    SDL_GPUCopyPass* copy = SDL_BeginGPUCopyPass(cmd);
    SDL_GPUTextureTransferInfo src{};
    src.transfer_buffer = tb;
    src.pixels_per_row = static_cast<uint32_t>(w);
    src.rows_per_layer = static_cast<uint32_t>(h);
    SDL_GPUTextureRegion dst{};
    dst.texture = texture_;
    dst.w = static_cast<uint32_t>(w);
    dst.h = static_cast<uint32_t>(h);
    dst.d = 1;
    SDL_UploadToGPUTexture(copy, &src, &dst, false);
    SDL_EndGPUCopyPass(copy);
    SDL_SubmitGPUCommandBuffer(cmd);
    SDL_ReleaseGPUTransferBuffer(device_, tb);
    quadDirty_ = true;
    return true;
}

bool Presenter::UploadGainTexture(const Starview::RawImageFrame& f) {
    const auto* aux = f.auxLayer.get();
    if (!aux || aux->width <= 0 || aux->height <= 0) return false;

    // ISO 21496-1 gain maps are 1-channel (grayscale JPEG) or 3-channel
    // (colour gain map JPEG -> libjpeg RGBA, bpp=4). Upload either into an
    // RGBA8 texture so the shader can read rgb (and use .r for single channel).
    const bool gainRgba = (aux->bytesPerPixel == 4);
    gainRgba_ = gainRgba;

    SDL_GPUTextureCreateInfo info{};
    info.type = SDL_GPU_TEXTURETYPE_2D;
    info.format = gainRgba ? SDL_GPU_TEXTUREFORMAT_R8G8B8A8_UNORM
                           : SDL_GPU_TEXTUREFORMAT_R8_UNORM;
    info.usage = SDL_GPU_TEXTUREUSAGE_SAMPLER;
    info.width = static_cast<uint32_t>(aux->width);
    info.height = static_cast<uint32_t>(aux->height);
    info.layer_count_or_depth = 1;
    info.num_levels = 1;
    gainTexture_ = SDL_CreateGPUTexture(device_, &info);
    if (!gainTexture_) return false;

    const uint32_t rowBytes = static_cast<uint32_t>(aux->width) * (gainRgba ? 4u : 1u);
    SDL_GPUTransferBufferCreateInfo tbInfo{};
    tbInfo.usage = SDL_GPU_TRANSFERBUFFERUSAGE_UPLOAD;
    tbInfo.size = rowBytes * static_cast<uint32_t>(aux->height);
    SDL_GPUTransferBuffer* tb = SDL_CreateGPUTransferBuffer(device_, &tbInfo);
    if (!tb) return false;
    uint8_t* map = static_cast<uint8_t*>(SDL_MapGPUTransferBuffer(device_, tb, false));
    if (!map) {
        SDL_ReleaseGPUTransferBuffer(device_, tb);
        return false;
    }
    for (int y = 0; y < aux->height; ++y) {
        std::memcpy(map + static_cast<size_t>(y) * rowBytes,
                    aux->pixels + static_cast<size_t>(y) * aux->stride, rowBytes);
    }
    SDL_UnmapGPUTransferBuffer(device_, tb);

    SDL_GPUCommandBuffer* cmd = SDL_AcquireGPUCommandBuffer(device_);
    if (!cmd) {
        SDL_ReleaseGPUTransferBuffer(device_, tb);
        return false;
    }
    SDL_GPUCopyPass* copy = SDL_BeginGPUCopyPass(cmd);
    SDL_GPUTextureTransferInfo src{};
    src.transfer_buffer = tb;
    src.pixels_per_row = static_cast<uint32_t>(aux->width);
    src.rows_per_layer = static_cast<uint32_t>(aux->height);
    SDL_GPUTextureRegion dst{};
    dst.texture = gainTexture_;
    dst.w = static_cast<uint32_t>(aux->width);
    dst.h = static_cast<uint32_t>(aux->height);
    dst.d = 1;
    SDL_UploadToGPUTexture(copy, &src, &dst, false);
    SDL_EndGPUCopyPass(copy);
    SDL_SubmitGPUCommandBuffer(cmd);
    SDL_ReleaseGPUTransferBuffer(device_, tb);

    // Pack the ISO 21496-1 parameters into five vec4 push-uniform slots.
    // gainMapMin/Max are already log2(boost) in the metadata (per ISO 21496-1);
    // the shader expects log2 units, so pass them straight through.
    const auto& pl = f.shaderPayload;
    for (int i = 0; i < 3; ++i) {
        payload_[i] = pl.gainMapMin[i];
        payload_[4 + i] = pl.gainMapMax[i];
        payload_[8 + i] = 1.0f / (pl.gamma[i] > 0.0f ? pl.gamma[i] : 1.0f);
        payload_[12 + i] = pl.offsetSdr[i];
    }
    payload_[3] = 0.0f;  // weight, filled at present time
    payload_[7] = 1.0f;  // normalize: extended-linear target (1.0 = SDR white)
    payload_[11] = 0.0f;
    payload_[15] = pl.offsetHdr[0];
    payload_[16] = pl.offsetHdr[1];
    payload_[17] = pl.offsetHdr[2];
    payload_[18] = payload_[19] = 0.0f;
    payload_[20] = payload_[21] = payload_[22] = payload_[23] = 0.0f; // v5
    // v6..v8: base primaries -> BT.2020 gamut matrix (identity default;
    // UploadFrame fills it from the frame's colour metadata).
    for (int i = 0; i < 12; ++i)
        payload_[24 + i] = 0.0f;
    payload_[24] = payload_[29] = payload_[34] = 1.0f; // identity 3x3 in v6..v8
    gainCapacityMin_ = pl.hdrCapacityMin;
    gainCapacityMax_ = pl.hdrCapacityMax;
    hasGainMap_ = true;
    return true;
}

bool Presenter::UploadQuadVerts(SDL_GPUCommandBuffer* cmd, SDL_GPUBuffer* target,
                                const float* verts, int count) {
    const uint32_t bytes = static_cast<uint32_t>(sizeof(float) * 4 * count);
    SDL_GPUTransferBufferCreateInfo tbInfo{};
    tbInfo.usage = SDL_GPU_TRANSFERBUFFERUSAGE_UPLOAD;
    tbInfo.size = bytes;
    SDL_GPUTransferBuffer* tb = SDL_CreateGPUTransferBuffer(device_, &tbInfo);
    if (!tb) return false;
    void* map = SDL_MapGPUTransferBuffer(device_, tb, false);
    if (!map) {
        SDL_ReleaseGPUTransferBuffer(device_, tb);
        return false;
    }
    std::memcpy(map, verts, bytes);
    SDL_UnmapGPUTransferBuffer(device_, tb);

    SDL_GPUCopyPass* copy = SDL_BeginGPUCopyPass(cmd);
    SDL_GPUTransferBufferLocation src{};
    src.transfer_buffer = tb;
    SDL_GPUBufferRegion dst{};
    dst.buffer = target;
    dst.size = bytes;
    SDL_UploadToGPUBuffer(copy, &src, &dst, false);
    SDL_EndGPUCopyPass(copy);
    SDL_ReleaseGPUTransferBuffer(device_, tb);
    return true;
}

void Presenter::SetViewTransform(float zoom, float panX, float panY) {
    if (zoom != viewZoom_ || panX != panX_ || panY != panY_) {
        viewZoom_ = zoom;
        panX_ = panX;
        panY_ = panY;
        quadDirty_ = true;
    }
}

void Presenter::SetExifOrientation(int orientation) {
    const int o = (orientation >= 1 && orientation <= 8) ? orientation : 1;
    if (o != orientation_) {
        if (getenv("SV_BOOT_TRACE"))
            std::fprintf(stderr, "[boot-trace] orient %d -> %d at=%u\n", orientation_, o, SDL_GetTicks());
        orientation_ = o;
        quadDirty_ = true;
    }
}

float Presenter::FitZoom(uint32_t swapW, uint32_t swapH) const {
    // Visual (displayed) size: 90/270 EXIF orientations swap width/height.
    int lw = layoutW_ > 0 ? layoutW_ : texW_;
    int lh = layoutH_ > 0 ? layoutH_ : texH_;
    if (VisualSwapped()) std::swap(lw, lh);
    if (lw <= 0 || lh <= 0 || swapW == 0 || swapH == 0) return 1.0f;
    const float fit = std::min(static_cast<float>(swapW) / lw,
                               static_cast<float>(swapH) / lh);
    // An image that already fits stays at 100%.
    return std::min(fit, 1.0f);
}

// EXIF orientation applied at draw time (same model as the Windows
// CompositionEngine: flip about the centre, then rotate; 90/270 swap the
// on-screen width/height). Source UV -> displayed normalized (a,b), y down.
//   1 (x,y)  2 (-x,y)  3 (-x,-y)  4 (x,-y)
//   5 (y,x)  6 (-y,x)  7 (-y,-x)  8 (y,-x)
static inline void ExifMapUv(float u, float v, int orientation, float* a, float* b) {
    const float x = 2.0f * u - 1.0f;
    const float y = 2.0f * v - 1.0f;
    float X = x, Y = y;
    switch (orientation) {
        case 2: X = -x; Y = y; break;
        case 3: X = -x; Y = -y; break;
        case 4: X = x; Y = -y; break;
        case 5: X = y; Y = x; break;
        case 6: X = -y; Y = x; break;
        case 7: X = -y; Y = -x; break;
        case 8: X = y; Y = -x; break;
        default: break;
    }
    *a = (X + 1.0f) * 0.5f;
    *b = (Y + 1.0f) * 0.5f;
}

void Presenter::MapUvToVisual(float u, float v, int srcW, int srcH, float* a,
                              float* b) const {
    (void)srcW; (void)srcH;
    ExifMapUv(u, v, orientation_, a, b);
}

void Presenter::BuildImageQuadU(float* out, uint32_t swapW, uint32_t swapH,
                                float u0, float u1) const {
    const float sw = static_cast<float>(swapW);
    const float sh = static_cast<float>(swapH);
    int iw0 = layoutW_ > 0 ? layoutW_ : texW_;
    int ih0 = layoutH_ > 0 ? layoutH_ : texH_;
    if (iw0 <= 0 || ih0 <= 0) {
        for (int i = 0; i < 24; ++i) out[i] = 0.0f;
        return;
    }
    const bool swapWH = VisualSwapped();
    const float iw = static_cast<float>(swapWH ? ih0 : iw0);
    const float ih = static_cast<float>(swapWH ? iw0 : ih0);
    const float zoom = viewZoom_ > 0.0f ? viewZoom_ : FitZoom(swapW, swapH);
    const float dw = iw * zoom;
    const float dh = ih * zoom;
    // Below 100% the image is always centred (no panning).
    const float px = (zoom < 1.0f) ? 0.0f : panX_;
    const float py = (zoom < 1.0f) ? 0.0f : panY_;
    const float x0 = (sw - dw) * 0.5f + px;
    const float y0 = (sh - dh) * 0.5f + py;
    auto ndcX = [&](float x) { return 2.0f * x / sw - 1.0f; };
    auto ndcY = [&](float y) { return 1.0f - 2.0f * y / sh; };
    // Source sub-rect (u0..u1 x 0..1) corners, mapped to display positions.
    const float su[4] = {u0, u1, u1, u0};
    const float sv[4] = {0.0f, 0.0f, 1.0f, 1.0f};
    float px4[4], py4[4];
    for (int i = 0; i < 4; ++i) {
        float a = 0, b = 0;
        ExifMapUv(su[i], sv[i], orientation_, &a, &b);
        px4[i] = ndcX(x0 + dw * a);
        py4[i] = ndcY(y0 + dh * b);
    }
    // Two triangles: corners (0,1,2) and (0,2,3).
    const float v[24] = {
        px4[0], py4[0], su[0], sv[0],
        px4[1], py4[1], su[1], sv[1],
        px4[2], py4[2], su[2], sv[2],
        px4[0], py4[0], su[0], sv[0],
        px4[2], py4[2], su[2], sv[2],
        px4[3], py4[3], su[3], sv[3],
    };
    std::memcpy(out, v, sizeof(v));
}

void Presenter::BuildImageQuad(float* out, uint32_t swapW, uint32_t swapH) const {
    BuildImageQuadU(out, swapW, swapH, 0.0f, 1.0f);
}

void Presenter::BuildOverlayQuad(float* out, uint32_t swapW, uint32_t swapH) {
    (void)swapW;
    (void)swapH;
    const float v[24] = {
        -1.f, 1.f, 0.f, 0.f,  1.f, 1.f, 1.f, 0.f,  1.f, -1.f, 1.f, 1.f,
        -1.f, 1.f, 0.f, 0.f,  1.f, -1.f, 1.f, 1.f, -1.f, -1.f, 0.f, 1.f,
    };
    std::memcpy(out, v, sizeof(v));
}

bool Presenter::UploadOverlay(const uint8_t* rgba, int w, int h) {
    if (!device_ || !rgba || w <= 0 || h <= 0) return false;
    if (!overlayTexture_ || overlayW_ != w || overlayH_ != h) {
        if (overlayTexture_) SDL_ReleaseGPUTexture(device_, overlayTexture_);
        SDL_GPUTextureCreateInfo info{};
        info.type = SDL_GPU_TEXTURETYPE_2D;
        info.format = SDL_GPU_TEXTUREFORMAT_R8G8B8A8_UNORM;
        info.usage = SDL_GPU_TEXTUREUSAGE_SAMPLER;
        info.width = static_cast<uint32_t>(w);
        info.height = static_cast<uint32_t>(h);
        info.layer_count_or_depth = 1;
        info.num_levels = 1;
        overlayTexture_ = SDL_CreateGPUTexture(device_, &info);
        if (!overlayTexture_) return false;
        overlayW_ = w;
        overlayH_ = h;
    }

    const uint32_t rowBytes = static_cast<uint32_t>(w) * 4;
    SDL_GPUTransferBufferCreateInfo tbInfo{};
    tbInfo.usage = SDL_GPU_TRANSFERBUFFERUSAGE_UPLOAD;
    tbInfo.size = rowBytes * static_cast<uint32_t>(h);
    SDL_GPUTransferBuffer* tb = SDL_CreateGPUTransferBuffer(device_, &tbInfo);
    if (!tb) return false;
    uint8_t* map = static_cast<uint8_t*>(SDL_MapGPUTransferBuffer(device_, tb, false));
    if (!map) {
        SDL_ReleaseGPUTransferBuffer(device_, tb);
        return false;
    }
    std::memcpy(map, rgba, tbInfo.size);
    SDL_UnmapGPUTransferBuffer(device_, tb);

    SDL_GPUCommandBuffer* cmd = SDL_AcquireGPUCommandBuffer(device_);
    if (!cmd) {
        SDL_ReleaseGPUTransferBuffer(device_, tb);
        return false;
    }
    SDL_GPUCopyPass* copy = SDL_BeginGPUCopyPass(cmd);
    SDL_GPUTextureTransferInfo src{};
    src.transfer_buffer = tb;
    src.pixels_per_row = static_cast<uint32_t>(w);
    src.rows_per_layer = static_cast<uint32_t>(h);
    SDL_GPUTextureRegion dst{};
    dst.texture = overlayTexture_;
    dst.w = static_cast<uint32_t>(w);
    dst.h = static_cast<uint32_t>(h);
    dst.d = 1;
    SDL_UploadToGPUTexture(copy, &src, &dst, false);
    SDL_EndGPUCopyPass(copy);
    SDL_SubmitGPUCommandBuffer(cmd);
    SDL_ReleaseGPUTransferBuffer(device_, tb);
    return true;
}

void Presenter::ClearOverlay() {
    if (overlayTexture_) SDL_ReleaseGPUTexture(device_, overlayTexture_);
    overlayTexture_ = nullptr;
    overlayW_ = overlayH_ = 0;
}

bool Presenter::CreateUiPipeline(SDL_GPUTextureFormat targetFormat) {
    SDL_GPUShader* vs = MakeShader(device_, "quad.vert.spv", SDL_GPU_SHADERSTAGE_VERTEX, 0, 0);
    SDL_GPUShader* fs = MakeShader(device_, "ui.frag.spv", SDL_GPU_SHADERSTAGE_FRAGMENT, 1, 1);
    if (!vs || !fs) {
        if (vs) SDL_ReleaseGPUShader(device_, vs);
        if (fs) SDL_ReleaseGPUShader(device_, fs);
        return false;
    }

    SDL_GPUVertexBufferDescription vbDesc{};
    vbDesc.slot = 0;
    vbDesc.pitch = sizeof(QuadVertex);
    vbDesc.input_rate = SDL_GPU_VERTEXINPUTRATE_VERTEX;

    SDL_GPUVertexAttribute attrs[2]{};
    attrs[0].location = 0;
    attrs[0].buffer_slot = 0;
    attrs[0].format = SDL_GPU_VERTEXELEMENTFORMAT_FLOAT2;
    attrs[0].offset = 0;
    attrs[1].location = 1;
    attrs[1].buffer_slot = 0;
    attrs[1].format = SDL_GPU_VERTEXELEMENTFORMAT_FLOAT2;
    attrs[1].offset = sizeof(float) * 2;

    SDL_GPUVertexInputState vis{};
    vis.vertex_buffer_descriptions = &vbDesc;
    vis.num_vertex_buffers = 1;
    vis.vertex_attributes = attrs;
    vis.num_vertex_attributes = 2;

    SDL_GPUColorTargetBlendState blend{};
    blend.src_color_blendfactor = SDL_GPU_BLENDFACTOR_SRC_ALPHA;
    blend.dst_color_blendfactor = SDL_GPU_BLENDFACTOR_ONE_MINUS_SRC_ALPHA;
    blend.color_blend_op = SDL_GPU_BLENDOP_ADD;
    blend.src_alpha_blendfactor = SDL_GPU_BLENDFACTOR_ONE;
    blend.dst_alpha_blendfactor = SDL_GPU_BLENDFACTOR_ONE_MINUS_SRC_ALPHA;
    blend.alpha_blend_op = SDL_GPU_BLENDOP_ADD;
    blend.enable_blend = true;

    SDL_GPUColorTargetDescription colorDesc{};
    colorDesc.format = targetFormat;
    colorDesc.blend_state = blend;

    SDL_GPUGraphicsPipelineTargetInfo targetInfo{};
    targetInfo.color_target_descriptions = &colorDesc;
    targetInfo.num_color_targets = 1;

    SDL_GPUGraphicsPipelineCreateInfo info{};
    info.vertex_shader = vs;
    info.fragment_shader = fs;
    info.vertex_input_state = vis;
    info.primitive_type = SDL_GPU_PRIMITIVETYPE_TRIANGLELIST;
    info.rasterizer_state.fill_mode = SDL_GPU_FILLMODE_FILL;
    info.rasterizer_state.cull_mode = SDL_GPU_CULLMODE_NONE;
    info.rasterizer_state.front_face = SDL_GPU_FRONTFACE_COUNTER_CLOCKWISE;
    info.multisample_state.sample_count = SDL_GPU_SAMPLECOUNT_1;
    info.target_info = targetInfo;

    SDL_GPUGraphicsPipeline* pipe = SDL_CreateGPUGraphicsPipeline(device_, &info);
    SDL_ReleaseGPUShader(device_, vs);
    SDL_ReleaseGPUShader(device_, fs);
    if (!pipe) {
        std::fprintf(stderr, "gpu_presenter: ui pipeline failed: %s\n", SDL_GetError());
        return false;
    }
    const int idx = (targetFormat == SDL_GPU_TEXTUREFORMAT_INVALID) ? 0 : 1;
    // keyed simply: reuse whichever slot matches the format
    if (uiPipe_[0] && uiPipeFormat_[0] == targetFormat) {
        SDL_ReleaseGPUGraphicsPipeline(device_, uiPipe_[0]);
        uiPipe_[0] = pipe;
    } else if (uiPipe_[1] && uiPipeFormat_[1] == targetFormat) {
        SDL_ReleaseGPUGraphicsPipeline(device_, uiPipe_[1]);
        uiPipe_[1] = pipe;
    } else {
        int slot = uiPipe_[0] ? (uiPipe_[1] ? idx : 1) : 0;
        if (uiPipe_[slot]) SDL_ReleaseGPUGraphicsPipeline(device_, uiPipe_[slot]);
        uiPipe_[slot] = pipe;
        uiPipeFormat_[slot] = targetFormat;
    }
    return true;
}

void Presenter::Present() {
    if (!initialised_ || !device_) return;

    // Pick the swapchain composition for the current frame.
    const bool wantHdr = (frameKind_ != Kind::Sdr) && hdrAvailable_;
    if (wantHdr != hdrActive_) {
        const bool ok = ApplyComposition(wantHdr);
        if (getenv("SV_BOOT_TRACE")) {
            const SDL_PropertiesID wp = SDL_GetWindowProperties(window_);
            std::fprintf(stderr,
                         "[boot-trace] swapchain -> %s ok=%d active=%d white=%.1f fmt=%d\n",
                         wantHdr ? "HDR10_ST2084" : "SDR", ok ? 1 : 0,
                         hdrActive_ ? 1 : 0,
                         SDL_GetFloatProperty(wp, SDL_PROP_WINDOW_SDR_WHITE_LEVEL_FLOAT, -1.0f),
                         static_cast<int>(targetFormat_));
        }
        if (!ok && wantHdr) ApplyComposition(false);
    }

    SDL_GPUCommandBuffer* cmd = SDL_AcquireGPUCommandBuffer(device_);
    if (!cmd) return;

    SDL_GPUTexture* swap = nullptr;
    uint32_t sw = 0, sh = 0;
    if (!SDL_WaitAndAcquireGPUSwapchainTexture(cmd, window_, &swap, &sw, &sh)) {
        SDL_SubmitGPUCommandBuffer(cmd);
        return;
    }
    if (!swap) {
        SDL_SubmitGPUCommandBuffer(cmd);
        return;
    }

    // --- image quad --------------------------------------------------------
    const bool split = gainMapSplit_ && hasGainMap_ && frameKind_ == Kind::GainMap;
    float imageVerts[24] = {};
    if (texture_ && !split) {
        BuildImageQuad(imageVerts, sw, sh);
        if (quadDirty_ || std::memcmp(imageVerts, lastQuad_, sizeof(imageVerts)) != 0) {
            UploadQuadVerts(cmd, vertexBuffer_, imageVerts, 6);
            std::memcpy(lastQuad_, imageVerts, sizeof(imageVerts));
            quadDirty_ = false;
        }
    } else if (texture_ && split) {
        // Left half: plain JPEG base (u 0..0.5). Right half: gain map applied
        // (u 0.5..1), so the two halves meet exactly at the window centre.
        float leftVerts[24] = {}, rightVerts[24] = {};
        BuildImageQuadU(leftVerts, sw, sh, 0.0f, 0.5f);
        BuildImageQuadU(rightVerts, sw, sh, 0.5f, 1.0f);
        UploadQuadVerts(cmd, splitVertexBuffer_, leftVerts, 6);
        UploadQuadVerts(cmd, vertexBuffer_, rightVerts, 6);
        quadDirty_ = false;
    }

    // --- overlay quad ------------------------------------------------------
    bool uploadOverlayQuad = false;
    static float lastOverlayQuad[24] = {};
    if (overlayTexture_) {
        float ov[24];
        BuildOverlayQuad(ov, sw, sh);
        if (std::memcmp(ov, lastOverlayQuad, sizeof(ov)) != 0) {
            UploadQuadVerts(cmd, uiVertexBuffer_, ov, 6);
            std::memcpy(lastOverlayQuad, ov, sizeof(ov));
            uploadOverlayQuad = true;
        }
    }
    (void)uploadOverlayQuad;

    SDL_GPUColorTargetInfo ct{};
    ct.texture = swap;
    ct.clear_color = SDL_FColor{0.02f, 0.02f, 0.025f, 1.0f};
    ct.load_op = SDL_GPU_LOADOP_CLEAR;
    ct.store_op = SDL_GPU_STOREOP_STORE;
    SDL_GPURenderPass* pass = SDL_BeginGPURenderPass(cmd, &ct, 1, nullptr);

    if (texture_) {
        const int idx = static_cast<int>(frameKind_);
        if ((!pipelines_[idx] || cachedTarget_ != targetFormat_) &&
            CreatePipeline(frameKind_, targetFormat_)) {
            cachedTarget_ = targetFormat_;
            cachedKind_ = frameKind_;
        }
        if (pipelines_[idx]) {
            SDL_BindGPUGraphicsPipeline(pass, pipelines_[idx]);
            if (frameKind_ == Kind::HdrPq) {
                const HdrDisplayInfo di = QueryHdrDisplayInfo(window_);
                const float white = SdrWhiteNits(window_, di);
                // params + gamut matrix (3x3 row-major row vec3) -> 4 vec4s
                const float u[16] = {white, 0.0f, di.maxScRgb, kHdrRefWhiteNits,
                                     pqGamut_[0], pqGamut_[1], pqGamut_[2], 0.0f,
                                     pqGamut_[3], pqGamut_[4], pqGamut_[5], 0.0f,
                                     pqGamut_[6], pqGamut_[7], pqGamut_[8], 0.0f};
                if (getenv("SV_BOOT_TRACE"))
                    std::fprintf(stderr,
                                 "[boot-trace] pq present: white=%.1f range=[%.4f..%.3f] fmt=%d gamut=[%.3f %.3f %.3f; %.3f %.3f %.3f; %.3f %.3f %.3f]\n",
                                 white, di.minScRgb, di.maxScRgb, static_cast<int>(targetFormat_),
                                 pqGamut_[0], pqGamut_[1], pqGamut_[2],
                                 pqGamut_[3], pqGamut_[4], pqGamut_[5],
                                 pqGamut_[6], pqGamut_[7], pqGamut_[8]);
                SDL_PushGPUFragmentUniformData(cmd, 0, u, sizeof(u));
            }
            if (frameKind_ == Kind::HdrLinear) {
                const HdrDisplayInfo di = QueryHdrDisplayInfo(window_);
                const float u[16] = {di.minScRgb, di.maxScRgb,
                                     kHdrRefWhiteNits, 1.0f,
                                     linearGamut_[0], linearGamut_[1], linearGamut_[2], 0.0f,
                                     linearGamut_[3], linearGamut_[4], linearGamut_[5], 0.0f,
                                     linearGamut_[6], linearGamut_[7], linearGamut_[8], 0.0f};
                SDL_PushGPUFragmentUniformData(cmd, 0, u, sizeof(u));
            }
            if (frameKind_ == Kind::GainMap && hasGainMap_) {
                const HdrDisplayInfo di = QueryHdrDisplayInfo(window_);
                const float white = SdrWhiteNits(window_, di);
                if (getenv("SV_BOOT_TRACE")) {
                    std::fprintf(stderr,
                                 "[boot-trace] gainmap: src=%s white=%.1f peak=%.1f "
                                 "range=[%.4f..%.3f] split=%d gamut=[%.3f %.3f %.3f; %.3f %.3f %.3f; %.3f %.3f %.3f]\n",
                                 di.fromKWin ? "kwin" : "sdl", white, di.peakNits,
                                 di.minScRgb, di.maxScRgb, split ? 1 : 0,
                                 payload_[24], payload_[25], payload_[26],
                                 payload_[28], payload_[29], payload_[30],
                                 payload_[32], payload_[33], payload_[34]);
                }
                payload_[3] = 1.0f;         // weight: full gain map (tev default)
                payload_[11] = di.minScRgb; // v2.w: lower clamp
                payload_[18] = white;       // v4.z: display SDR white (nits)
                payload_[19] = di.maxScRgb; // v4.w: upper clamp
                payload_[21] = kHdrRefWhiteNits; // v5.y: >0 -> PQ out, reference white nits
                payload_[22] = gainRgba_ ? 1.0f : 0.0f; // v5.z: 1 = RGB (3-channel) gain map
                SDL_GPUTextureSamplerBinding ts[2] = {
                    {texture_, sampler_}, {gainTexture_, sampler_}};
                SDL_BindGPUFragmentSamplers(pass, 0, ts, 2);
                if (split) {
                    // A/B: right half keeps the gain map (v5.x = 0), left half
                    // renders the plain sRGB base (v5.x = 1).
                    payload_[20] = 0.0f;
                    SDL_PushGPUFragmentUniformData(cmd, 0, payload_, sizeof(payload_));
                    SDL_GPUBufferBinding vbR{vertexBuffer_, 0};
                    SDL_BindGPUVertexBuffers(pass, 0, &vbR, 1);
                    SDL_DrawGPUPrimitives(pass, 6, 1, 0, 0);
                    SDL_GPUBufferBinding vbL{splitVertexBuffer_, 0};
                    SDL_BindGPUVertexBuffers(pass, 0, &vbL, 1);
                    payload_[20] = 1.0f;
                    SDL_PushGPUFragmentUniformData(cmd, 0, payload_, sizeof(payload_));
                    SDL_DrawGPUPrimitives(pass, 6, 1, 0, 0);
                } else {
                    payload_[20] = 0.0f;
                    SDL_PushGPUFragmentUniformData(cmd, 0, payload_, sizeof(payload_));
                    SDL_GPUBufferBinding vb{vertexBuffer_, 0};
                    SDL_BindGPUVertexBuffers(pass, 0, &vb, 1);
                    SDL_DrawGPUPrimitives(pass, 6, 1, 0, 0);
                }
            } else {
                SDL_GPUBufferBinding vb{vertexBuffer_, 0};
                SDL_BindGPUVertexBuffers(pass, 0, &vb, 1);
                SDL_GPUTextureSamplerBinding ts{texture_, sampler_};
                SDL_BindGPUFragmentSamplers(pass, 0, &ts, 1);
                SDL_DrawGPUPrimitives(pass, 6, 1, 0, 0);
            }
        }
    }

    // --- preview -> final crossfade (0.2 s) --------------------------------
    if (fadeTexture_ && fadeMs_ > 0) {
        const uint64_t elapsed = SDL_GetTicks() - fadeStartMs_;
        if (elapsed >= fadeMs_) {
            ReleaseFadeTexture();
        } else {
            const float t01 = static_cast<float>(elapsed) / static_cast<float>(fadeMs_);
            SDL_GPUGraphicsPipeline* ui = nullptr;
            for (int i = 0; i < 2; ++i)
                if (uiPipe_[i] && uiPipeFormat_[i] == targetFormat_) ui = uiPipe_[i];
            if (!ui && CreateUiPipeline(targetFormat_)) {
                for (int i = 0; i < 2; ++i)
                    if (uiPipe_[i] && uiPipeFormat_[i] == targetFormat_) ui = uiPipe_[i];
            }
            if (ui && vertexBuffer_) {
                // alpha of the old (preview) layer fades 1 -> 0; the new frame
                // underneath is already fully opaque.
                const float fadeAlpha = 1.0f - t01;
                SDL_BindGPUGraphicsPipeline(pass, ui);
                const float uiParams[4] = {hdrActive_ ? 1.0f : 0.0f,
                                           hdrActive_ ? 1.0f : 0.0f,
                                           kHdrRefWhiteNits, fadeAlpha};
                SDL_PushGPUFragmentUniformData(cmd, 0, uiParams, sizeof(uiParams));
                SDL_GPUBufferBinding vb{vertexBuffer_, 0};
                SDL_BindGPUVertexBuffers(pass, 0, &vb, 1);
                SDL_GPUTextureSamplerBinding ts{fadeTexture_, sampler_};
                SDL_BindGPUFragmentSamplers(pass, 0, &ts, 1);
                SDL_DrawGPUPrimitives(pass, 6, 1, 0, 0);
            }
        }
    }

    // --- overlay UI --------------------------------------------------------
    if (overlayTexture_) {
        // find/create a UI pipeline for this swapchain format
        SDL_GPUGraphicsPipeline* ui = nullptr;
        for (int i = 0; i < 2; ++i) {
            if (uiPipe_[i] && uiPipeFormat_[i] == targetFormat_) ui = uiPipe_[i];
        }
        if (!ui && CreateUiPipeline(targetFormat_)) {
            for (int i = 0; i < 2; ++i) {
                if (uiPipe_[i] && uiPipeFormat_[i] == targetFormat_) ui = uiPipe_[i];
            }
        }
        if (ui) {
            SDL_BindGPUGraphicsPipeline(pass, ui);
            const float uiParams[4] = {hdrActive_ ? 1.0f : 0.0f,
                                       hdrActive_ ? 1.0f : 0.0f,
                                       kHdrRefWhiteNits, 1.0f};
            SDL_PushGPUFragmentUniformData(cmd, 0, uiParams, sizeof(uiParams));
            SDL_GPUBufferBinding vb{uiVertexBuffer_, 0};
            SDL_BindGPUVertexBuffers(pass, 0, &vb, 1);
            SDL_GPUTextureSamplerBinding ts{overlayTexture_, sampler_};
            SDL_BindGPUFragmentSamplers(pass, 0, &ts, 1);
            SDL_DrawGPUPrimitives(pass, 6, 1, 0, 0);
        }
    }

    SDL_EndGPURenderPass(pass);
    SDL_SubmitGPUCommandBuffer(cmd);
}

void Presenter::Shutdown() {
    if (!device_) return;
    SDL_WaitForGPUIdle(device_);
    ReleaseTexture();
    ReleaseFadeTexture();
    ReleaseGainTexture();
    ClearOverlay();
    for (auto& p : pipelines_) {
        if (p) SDL_ReleaseGPUGraphicsPipeline(device_, p);
        p = nullptr;
    }
    for (auto& p : uiPipe_) {
        if (p) SDL_ReleaseGPUGraphicsPipeline(device_, p);
        p = nullptr;
    }
    if (vertexBuffer_) SDL_ReleaseGPUBuffer(device_, vertexBuffer_);
    if (uiVertexBuffer_) SDL_ReleaseGPUBuffer(device_, uiVertexBuffer_);
    if (splitVertexBuffer_) SDL_ReleaseGPUBuffer(device_, splitVertexBuffer_);
    splitVertexBuffer_ = nullptr;
    if (sampler_) SDL_ReleaseGPUSampler(device_, sampler_);
    vertexBuffer_ = nullptr;
    uiVertexBuffer_ = nullptr;
    sampler_ = nullptr;
    if (window_) SDL_ReleaseWindowFromGPUDevice(device_, window_);
    SDL_DestroyGPUDevice(device_);
    device_ = nullptr;
    initialised_ = false;
}

} // namespace svgpu
