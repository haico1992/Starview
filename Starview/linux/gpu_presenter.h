// ============================================================================
// gpu_presenter.h — Phase 4: SDL_GPU presentation with HDR swapchain support
// ----------------------------------------------------------------------------
// Owns the GPU device, window claim and the blit pipeline(s):
//   SDR 8-bit frames      -> SDR swapchain (sRGB pass-through)
//   FP16 scene-linear     -> HDR_EXTENDED_LINEAR swapchain (scRGB pass-through)
//   16-bit PQ frames      -> HDR_EXTENDED_LINEAR swapchain (PQ EOTF + gamut)
// Falls back to the SDR composition whenever HDR is unavailable.
// ============================================================================
#pragma once
#include <SDL3/SDL.h>
#include <cstdint>

struct GpuShaderPayload;

namespace Starview { struct RawImageFrame; }

namespace svgpu {

class Presenter {
public:
    Presenter() = default;
    ~Presenter() { Shutdown(); }
    Presenter(const Presenter&) = delete;
    Presenter& operator=(const Presenter&) = delete;

    bool Init(SDL_Window* window, bool debug);
    void Shutdown();
    // Drop any in-flight preview->final crossfade and preview layout state.
    void ClearPreviewTransition();

    // Upload a decoded frame. Chooses texture format + pipeline from the frame's
    // pixel format. Returns false when the format is unsupported.
    bool UploadFrame(const Starview::RawImageFrame& frame);
    // Upload a raw BGRA8 buffer (progressive preview snapshots).
    // logicalW/logicalH are the full-resolution image dimensions: the preview
    // is laid out (fit/zoom/pan) as if it were the final image, so the swap to
    // the full frame does not resize the picture on screen. 0 = use w/h.
    // exifOrientation (1..8) belongs to the uploaded pixels: it is applied
    // atomically with the texture swap so the *previous* image on screen is
    // never re-oriented when a new file starts loading.
    bool UploadBgra(const uint8_t* pixels, int w, int h, int stride,
                    int logicalW = 0, int logicalH = 0, int exifOrientation = 1);

    // Draw the current frame (or just clear) and present.
    void Present();

    // A/B split (toggled with H): left half shows the plain SDR JPEG base,
    // right half shows the frame with the Ultra HDR gain map applied.
    void SetGainMapSplit(bool on) { gainMapSplit_ = on; quadDirty_ = true; }
    bool GainMapSplit() const { return gainMapSplit_; }
    bool HasGainMap() const { return hasGainMap_; }

    // Reference white, in nits, used when PQ-encoding HDR output. SDL/Mesa never
    // call wp_color_manager.set_luminances for the swapchain surface, so KWin
    // treats the surface's reference white as the protocol default (203 nits)
    // and scales by outputSDRwhite/203. 203 makes the on-screen white match the
    // SDR white. (With the surface's rendering intent = relative, KWin skips
    // its tone-mapper and clamps at the panel peak, so the extended range shows
    // as authored — no extra boost is needed.)
    static constexpr float kHdrRefWhiteNits = 203.0f;

    // --- Phase 3: image view transform + UI overlay ------------------------
    // Zoom/pan: zoom 1.0 = 1 image pixel per window pixel, pan in window px
    // from the centred position. Applied to the image quad only.
    void SetViewTransform(float zoom, float panX, float panY);
    // EXIF orientation 1..8 (1 = normal). The quad builder maps the visual
    // rect to source UVs via flip+rotation like the Windows CompositionEngine
    // (VisualState: TotalRotation/FlipX), swapping the on-screen width/height
    // for 90/270. Set from the header at load time (so the preview is laid
    // out upright too); UploadFrame refreshes it from the frame.
    void SetExifOrientation(int orientation);
    int ExifOrientation() const { return orientation_; }

    // Fit-to-window zoom for the current swapchain and image (1.0 if image
    // fits and FitKeepsNative is set).
    float FitZoom(uint32_t swapW, uint32_t swapH) const;
    // Effective zoom when viewZoom_ == 0 (fit) is resolved at present time.
    float ViewZoom() const { return viewZoom_; }
    int ImageWidth() const { return texW_; }
    int ImageHeight() const { return texH_; }

    // Overlay canvas (straight-alpha RGBA8, window pixels). Upload on change,
    // draw every frame on top of the image with alpha blending.
    bool UploadOverlay(const uint8_t* rgba, int w, int h);
    void ClearOverlay();
    bool HasOverlay() const { return overlayTexture_ != nullptr; }

    // Re-evaluate HDR availability (window HDR state changed / display change).
    void OnHdrStateChanged();

    bool IsHdrActive() const { return hdrActive_; }
    bool IsHdrAvailable() const { return hdrAvailable_; }

private:
    enum class Kind { Sdr, HdrLinear, HdrPq, GainMap };

    struct Pipeline {
        SDL_GPUGraphicsPipeline* pipe = nullptr;
        Kind kind = Kind::Sdr;
        SDL_GPUTextureFormat targetFormat = SDL_GPU_TEXTUREFORMAT_INVALID;
    };

    bool CreateDeviceAndClaim(bool debug);
    bool ApplyComposition(bool hdr);
    bool CreatePipeline(Kind kind, SDL_GPUTextureFormat targetFormat);
    bool CreateUiPipeline(SDL_GPUTextureFormat targetFormat);
    void BuildImageQuad(float* outVerts, uint32_t swapW, uint32_t swapH) const;
    // Same as BuildImageQuad but only the u..(u1) fraction of the image width.
    void BuildImageQuadU(float* outVerts, uint32_t swapW, uint32_t swapH,
                         float u0, float u1) const;
    // Visual (displayed) dimensions: swapped for 90/270 orientation.
    bool VisualSwapped() const { return orientation_ >= 5 && orientation_ <= 8; }
    // Source UV (u,v in [0,1]) -> displayed normalized position (a,b in [0,1]).
    void MapUvToVisual(float u, float v, int srcW, int srcH, float* a,
                       float* b) const;
    static void BuildOverlayQuad(float* outVerts, uint32_t swapW, uint32_t swapH);
    bool CreateTexture(SDL_GPUTextureFormat format, uint32_t w, uint32_t h);
    bool UploadQuad(SDL_GPUCommandBuffer* cmd, uint32_t swapW, uint32_t swapH);
    bool UploadQuadVerts(SDL_GPUCommandBuffer* cmd, SDL_GPUBuffer* target,
                         const float* verts, int count);
    void ReleaseTexture();
    void ReleaseFadeTexture();
    void ReleaseGainTexture();
    bool UploadGainTexture(const Starview::RawImageFrame& frame);
    float payload_[36] = {}; // packed gain-map uniforms (9 vec4: v0..v5 + gamut 3x3)
    float gainCapacityMin_ = 0.0f, gainCapacityMax_ = 1.0f;

    SDL_Window* window_ = nullptr;
    SDL_GPUDevice* device_ = nullptr;
    SDL_GPUSampler* sampler_ = nullptr;
    SDL_GPUBuffer* vertexBuffer_ = nullptr;
    SDL_GPUTexture* texture_ = nullptr;
    SDL_GPUTexture* gainTexture_ = nullptr;
    SDL_GPUGraphicsPipeline* pipelines_[4] = {nullptr, nullptr, nullptr, nullptr};
    SDL_GPUGraphicsPipeline* uiPipe_[2] = {nullptr, nullptr}; // per target format
    SDL_GPUTextureFormat uiPipeFormat_[2] = {SDL_GPU_TEXTUREFORMAT_INVALID,
                                             SDL_GPU_TEXTUREFORMAT_INVALID};
    // Progressive preview shown before the full decode finishes: laid out at
    // the final image's size (layoutW_/layoutH_) and kept as fadeTexture_
    // while the real frame crossfades in over kFadeMs.
    bool isPreview_ = false;
    int layoutW_ = 0, layoutH_ = 0; // 0 = use the texture size
    SDL_GPUTexture* fadeTexture_ = nullptr;
    uint64_t fadeStartMs_ = 0;
    uint32_t fadeMs_ = 0;
    static constexpr uint32_t kFadeMs = 200;
    SDL_GPUTexture* overlayTexture_ = nullptr;
    int overlayW_ = 0, overlayH_ = 0;
    float viewZoom_ = 0.0f;  // 0 = fit (computed per swapchain size)
    int orientation_ = 1;    // EXIF 1..8
    float panX_ = 0.0f, panY_ = 0.0f;
    SDL_GPUBuffer* uiVertexBuffer_ = nullptr;
    SDL_GPUBuffer* splitVertexBuffer_ = nullptr; // A/B split: left half quad
    SDL_GPUGraphicsPipeline* cachedPipe_ = nullptr;
    SDL_GPUTextureFormat cachedTarget_ = SDL_GPU_TEXTUREFORMAT_INVALID;
    Kind cachedKind_ = Kind::Sdr;
    SDL_GPUTextureFormat targetFormat_ = SDL_GPU_TEXTUREFORMAT_INVALID;

    int texW_ = 0, texH_ = 0;
    SDL_GPUTextureFormat texFormat_ = SDL_GPU_TEXTUREFORMAT_INVALID;
    Kind frameKind_ = Kind::Sdr;
    // Source-primaries -> BT.709 gamut matrix for the PQ path, built from the
    // frame's colour metadata (row-major, identity for BT.709 sources).
    float pqGamut_[9] = {1, 0, 0, 0, 1, 0, 0, 0, 1};
    float linearGamut_[9] = {1, 0, 0, 0, 1, 0, 0, 0, 1};
    // Gain map texture layout: false = 1-channel R8, true = 3-channel RGBA8
    // (ISO 21496-1 colour gain map decoded by libjpeg as RGBA).
    bool gainRgba_ = false;
    bool quadDirty_ = true;
    bool hasGainMap_ = false;
    uint32_t lastSwapW_ = 0, lastSwapH_ = 0;
    float lastQuad_[24] = {};   // 6 verts x 4 floats
    bool hdrActive_ = false;
    bool hdrAvailable_ = false;
    bool gainMapSplit_ = false;
    bool initialised_ = false;
};

} // namespace svgpu
