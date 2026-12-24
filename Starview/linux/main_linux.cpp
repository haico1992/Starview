// ============================================================================
// main_linux.cpp — Phase 2/3/4: SDL3 window + instant-open boot + HDR present
// ----------------------------------------------------------------------------
// Boot order (mirrors the Windows architecture):
//   1. argv parse, kick BootPreloader decode worker BEFORE SDL/GPU init
//   2. window sized from the header parse (single-digit ms)
//   3. present a placeholder immediately, swap in the decoded frame when ready
//   4. if the display is HDR-capable and the content is HDR, transparently
//      re-decode with native float/HDR output and swap it in
//   5. single-instance handoff: a second launch forwards its path and exits
//
// Phase 3 overlay: info bar, window controls, settings modal (with GPU picker)
// drawn on a CPU canvas and composited by the presenter; zoom/pan view state.
//
// Usage: starview [--boot-trace] [--hdr] <image>
// ============================================================================
#include "pch.h"

#include "BootPreloader.h"
#include "ImageLoader.h"
#include "ImageTypes.h"
#include "StringUtils.h"
#include "gpu_presenter.h"
#include "gpu_select.h"
#include "sv_file_ops.h"
#include "sv_ini.h"
#include "sv_mime.h"
#include "sv_single_instance.h"
#include "ui_overlay.h"
#include "wl_activation.h"
#include "exif.h"
#include "AnimationDecoder.h"

#include <SDL3/SDL.h>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <condition_variable>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <unordered_map>
#include <vector>

namespace fs = std::filesystem;
using namespace Starview;

namespace {

bool LooksHdrExt(const std::wstring& p);

std::chrono::steady_clock::time_point g_t0;
bool g_trace = false;

// Borderless window hit-test: the top strip of the window (the height of the
// control pill row) drags the window, the three pill buttons stay clickable
// for the app, and the outer edge strips resize.
// SDL calls the callback in window points; the pill geometry is in UI units,
// which are the same points (the overlay multiplies them by the pixel scale
// when drawing on the canvas).
struct HitTestState {
    float winW = 0.0f;       // window size in points
    float winH = 0.0f;
    bool fullscreen = false;   // no window drag in fullscreen
    bool chromeVisible = true; // fullscreen hides the pill until revealed
    bool overlayModal = false; // settings/rename/menu: no chrome hits
};
HitTestState g_hitState;

SDL_HitTestResult SDLCALL SvHitTest(SDL_Window* /*win*/, const SDL_Point* p, void*) {
    if (!p || g_hitState.winW <= 0.0f || g_hitState.winH <= 0.0f) return SDL_HITTEST_NORMAL;
    const float x = static_cast<float>(p->x), y = static_cast<float>(p->y);
    const float W = g_hitState.winW, H = g_hitState.winH;

    // Edge resize strips come first (6 points).
    const float e = 6.0f;
    const bool l = x < e, r = x >= W - e, t = y < e, b = y >= H - e;
    if (l && t) return SDL_HITTEST_RESIZE_TOPLEFT;
    if (r && t) return SDL_HITTEST_RESIZE_TOPRIGHT;
    if (l && b) return SDL_HITTEST_RESIZE_BOTTOMLEFT;
    if (r && b) return SDL_HITTEST_RESIZE_BOTTOMRIGHT;
    if (t) return SDL_HITTEST_RESIZE_TOP;
    if (b) return SDL_HITTEST_RESIZE_BOTTOM;
    if (l) return SDL_HITTEST_RESIZE_LEFT;
    if (r) return SDL_HITTEST_RESIZE_RIGHT;

    if (!g_hitState.overlayModal && !g_hitState.fullscreen) {
        // The pill buttons must receive normal mouse events so the app's own
        // click handling (minimise / maximise / close) can act on them.
        if (g_hitState.chromeVisible) {
            const float w = svui::ControlPill::kW, h = svui::ControlPill::kH;
            const float margin = svui::ControlPill::kMargin;
            const float px = W - w - margin, py = margin;
            if (x >= px && x < px + w && y >= py && y < py + h) {
                // Buttons sit inside the pill with kPad padding.
                const float bx = px + svui::ControlPill::kPad;
                const float by = py + svui::ControlPill::kPad;
                const float bw = svui::ControlPill::kBtnW, bh = svui::ControlPill::kBtnH;
                const float gap = svui::ControlPill::kGap;
                for (int i = 0; i < 3; ++i) {
                    const float x0 = bx + i * (bw + gap);
                    if (x >= x0 && x < x0 + bw && y >= by && y < by + bh)
                        return SDL_HITTEST_NORMAL; // clickable button
                }
                return SDL_HITTEST_DRAGGABLE; // pill padding: drag handle
            }
        }
        // Hold anywhere on the top strip to move the window (title-bar-like).
        if (y < svui::ControlPill::kMargin + svui::ControlPill::kH)
            return SDL_HITTEST_DRAGGABLE;
    }
    return SDL_HITTEST_NORMAL;
}

void Trace(const char* what) {
    if (!g_trace) return;
    const double ms = std::chrono::duration<double, std::milli>(
                          std::chrono::steady_clock::now() - g_t0)
                          .count();
    std::fprintf(stderr, "[boot-trace] %8.2f ms  %s\n", ms, what);
}

// Per-image load timing (switching while the window is already open):
// reset at every loadPath(), then reported when the frame is uploaded.
std::chrono::steady_clock::time_point g_loadT0;
void TraceLoad(const char* what) {
    if (!g_trace) return;
    const double ms = std::chrono::duration<double, std::milli>(
                          std::chrono::steady_clock::now() - g_loadT0)
                          .count();
    std::fprintf(stderr, "[load-trace] %8.2f ms  %s\n", ms, what);
}

// --- neighbour prefetch ----------------------------------------------------
// Decode the previous 2 / next 2 siblings in a background thread so that
// switching (arrow keys / edge clicks) uploads an already-decoded frame.
// One worker, sequential decodes, small cache keyed by path; entries that
// fall out of the ±2 window are dropped. The in-flight decode is cancelled
// when the window moves (generation counter), so CPU is never wasted on a
// file the user already navigated away from.
class NeighborPrefetcher {
public:
    struct Entry {
        std::shared_ptr<RawImageFrame> frame;
        CImageLoader::ImageMetadata meta;
        std::wstring loader;
    };

    NeighborPrefetcher() = default;
    ~NeighborPrefetcher() { Stop(); }
    NeighborPrefetcher(const NeighborPrefetcher&) = delete;
    NeighborPrefetcher& operator=(const NeighborPrefetcher&) = delete;

    void SetHdrContext(bool hdrAvailable, bool forceHdr) {
        std::lock_guard lk(m_);
        hdrAvailable_ = hdrAvailable;
        forceHdr_ = forceHdr;
    }

    // Pause prefetch while the current image is still decoding (avoid
    // stealing CPU from the load the user is waiting on). Bumping the
    // generation also cancels an in-flight background decode.
    void SetHold(bool hold) {
        {
            std::lock_guard lk(m_);
            if (hold_ == hold) return;
            hold_ = hold;
            if (hold_) ++gen_;
        }
        cv_.notify_all();
    }

    void SetNeighbors(const std::vector<fs::path>& list, size_t idx, int radius = 2) {
        std::vector<std::wstring> want;
        for (int d = 1; d <= radius; ++d) {
            if (idx + static_cast<size_t>(d) < list.size())
                want.push_back(list[idx + static_cast<size_t>(d)].wstring());
            if (idx >= static_cast<size_t>(d))
                want.push_back(list[idx - static_cast<size_t>(d)].wstring());
        }
        {
            std::lock_guard lk(m_);
            want_ = std::move(want);
            ++gen_;
            // Drop cached frames that left the ±radius window.
            for (auto it = cache_.begin(); it != cache_.end();) {
                bool keep = false;
                for (const auto& w : want_)
                    if (w == it->first) { keep = true; break; }
                if (!keep) it = cache_.erase(it); else ++it;
            }
        }
        EnsureWorker();
        cv_.notify_all();
    }

    // Non-blocking: take a prefetched frame for `path` if it is ready.
    bool Take(const std::wstring& path, std::shared_ptr<RawImageFrame>* frame,
              CImageLoader::ImageMetadata* meta, std::wstring* loader) {
        std::lock_guard lk(m_);
        auto it = cache_.find(path);
        if (it == cache_.end()) return false;
        *frame = std::move(it->second.frame);
        if (meta) *meta = std::move(it->second.meta);
        if (loader) *loader = std::move(it->second.loader);
        cache_.erase(it);
        return true;
    }

    void Stop() {
        {
            std::lock_guard lk(m_);
            quit_ = true;
            ++gen_;
        }
        cv_.notify_all();
        if (thread_.joinable()) thread_.join();
    }

    // Block until the worker is not inside a decode. The preloader and the
    // prefetcher must never decode at the same time (two concurrent libjxl
    // decodes of the same file hung the app), so the foreground load calls
    // this after SetHold(true) cancels the worker's in-flight decode.
    void WaitIdle() {
        std::unique_lock lk(m_);
        cv_.wait(lk, [this]() { return !busy_; });
    }

private:
    struct CancelCtx {
        NeighborPrefetcher* self;
        uint64_t gen;
    };

    bool Cancelled(uint64_t gen) {
        std::lock_guard lk(m_);
        return quit_ || gen_ != gen;
    }

    std::wstring NextWantedLocked() const {
        for (const auto& w : want_)
            if (!cache_.count(w)) return w;
        return {};
    }

    void EnsureWorker() {
        if (thread_.joinable()) return;
        thread_ = std::thread([this]() { Run(); });
    }

    void Run() {
        for (;;) {
            std::wstring path;
            bool hdr = false;
            uint64_t gen = 0;
            {
                std::unique_lock lk(m_);
                cv_.wait(lk, [&]() {
                    return quit_ || (!hold_ && !NextWantedLocked().empty());
                });
                if (quit_) return;
                path = NextWantedLocked();
                if (path.empty()) continue;
                gen = gen_;
                hdr = forceHdr_ || (hdrAvailable_ && LooksHdrExt(path));
                busy_ = true;
            }

            CImageLoader loader;
            IWICImagingFactory* wic = nullptr;
            SvCreateWICImagingFactory(&wic);
            if (wic) loader.Initialize(wic);
            auto frame = std::make_shared<RawImageFrame>();
            CImageLoader::ImageMetadata m;
            std::wstring ldr;
            CancelCtx ctx{this, gen};
            Starview::SimplePredicate cancel{
                [](void* c) -> bool {
                    auto* x = static_cast<CancelCtx*>(c);
                    return x->self->Cancelled(x->gen);
                },
                &ctx};
            const auto t0 = std::chrono::steady_clock::now();
            const HRESULT hr = loader.LoadToFrame(
                path.c_str(), frame.get(), nullptr, 0, 0, &ldr, cancel, &m,
                /*allowFakeBase=*/true, /*isTitanMode=*/false,
                hdr ? -1.0f : 0.0f, Starview::ColorPrimaries::SRGB, nullptr,
                /*preserveFloat=*/hdr);
            if (wic) wic->Release();
            const double ms = std::chrono::duration<double, std::milli>(
                                   std::chrono::steady_clock::now() - t0)
                                   .count();
            if (SUCCEEDED(hr) && frame->IsValid()) {
                std::lock_guard lk(m_);
                if (gen_ == gen) {
                    cache_[path] = Entry{std::move(frame), std::move(m),
                                         std::move(ldr)};
                }
            }
            {
                std::lock_guard lk(m_);
                busy_ = false;
            }
            cv_.notify_all(); // wake WaitIdle()
            if (g_trace)
                std::fprintf(stderr, "[prefetch] %8.2f ms  %s\n", ms,
                             WideToUtf8(fs::path(path).filename().wstring()).c_str());
        }
    }

    std::mutex m_;
    std::condition_variable cv_;
    std::thread thread_;
    std::vector<std::wstring> want_;
    std::unordered_map<std::wstring, Entry> cache_;
    uint64_t gen_ = 0;
    bool quit_ = false;
    bool hold_ = false;
    bool busy_ = false;
    bool hdrAvailable_ = false;
    bool forceHdr_ = false;
};

bool IsSupportedFile(const fs::path& p) {
    static const char* kExts[] = {
        ".png", ".apng", ".jpg", ".jpeg", ".jpe", ".jfif", ".gif",
        ".webp", ".bmp", ".tif", ".tiff", ".jxl", ".avif", ".heic",
        ".hif", ".qoi", ".tga", ".ppm", ".pgm", ".pbm",
        ".pnm", ".wbmp", ".ico", ".cur",
        // RAW: LibRaw
        ".nef", ".nrw", ".cr2", ".cr3", ".crw", ".arw", ".srf", ".sr2",
        ".dng", ".orf", ".rw2", ".raw", ".raf", ".rwl", ".3fr", ".iiq",
        ".erf", ".mef", ".mrw", ".kdc", ".dcr", ".mos", ".x3f", ".pef",
        ".srw", ".r3d", ".ptx", ".cap", ".f4f", ".fff", ".gpr", ".braw",
        ".nkd",
    };
    std::string ext = p.extension().string();
    std::transform(ext.begin(), ext.end(), ext.begin(),
                   [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
    for (const char* e : kExts)
        if (ext == e) return true;
    return false;
}

std::vector<fs::path> ListSiblings(const fs::path& file) {
    std::vector<fs::path> out;
    std::error_code ec;
    const fs::path dir = file.parent_path().empty() ? fs::current_path(ec) : file.parent_path();
    for (const auto& e : fs::directory_iterator(dir, ec)) {
        if (e.is_regular_file(ec) && IsSupportedFile(e.path())) out.push_back(e.path());
    }
    std::sort(out.begin(), out.end(), [](const fs::path& a, const fs::path& b) {
        return svfileops::NaturalCompare(a.filename().wstring(), b.filename().wstring()) < 0;
    });
    return out;
}

// True when this format can carry HDR (PQ/HLG/gain map/16-bit float).
bool LooksHdr(const std::wstring& format) {
    return format == L"JXL" || format == L"AVIF" || format == L"HEIC" ||
           format == L"JPEG" || format == L"PNG" || format == L"TIFF" ||
           format == L"WEBP";
}

float ComputeUiScale(SDL_Window* window, int* outPw = nullptr, int* outPh = nullptr) {
    int pw = 0, ph = 0, lw = 0, lh = 0;
    SDL_GetWindowSizeInPixels(window, &pw, &ph);
    SDL_GetWindowSize(window, &lw, &lh);
    if (outPw) *outPw = pw;
    if (outPh) *outPh = ph;
    float scale = (lw > 0 && lh > 0) ? static_cast<float>(pw) / static_cast<float>(lw) : 1.0f;
    if (scale < 0.5f) scale = 1.0f; // fractional/1x Wayland reports 1.0 here
    return scale;
}

std::string UnitSize(uintmax_t bytes) {
    char buf[48];
    if (bytes >= 1024ull * 1024 * 1024)
        std::snprintf(buf, sizeof buf, "%.1f GB", bytes / (1024.0 * 1024 * 1024));
    else if (bytes >= 1024ull * 1024)
        std::snprintf(buf, sizeof buf, "%.1f MB", bytes / (1024.0 * 1024));
    else if (bytes >= 1024)
        std::snprintf(buf, sizeof buf, "%.1f KB", bytes / 1024.0);
    else
        std::snprintf(buf, sizeof buf, "%llu B", static_cast<unsigned long long>(bytes));
    return buf;
}

// --- settings persistence (Starview.ini [View] + [Graphics]) -----------
void LoadUiSettings(svui::Settings& st) {
    st.lightTheme = svini::GetInt(L"View", L"Theme", 0) != 0;
    st.showInfoBar = svini::GetInt(L"View", L"ShowInfoBar", 1) != 0;
    st.infoBarFontPt = std::clamp(static_cast<int>(svini::GetInt(L"View", L"InfoBarFontSize", 12)), 10, 24);
    // Position: 0..3 = floating corners, 4 = "Below the image" (docked strip).
    // Legacy InfoBarDocked=1 maps to 4 so existing configs keep their bar.
    const int corner = static_cast<int>(svini::GetInt(L"View", L"InfoBarCorner", 0));
    const bool legacyDocked = svini::GetInt(L"View", L"InfoBarDocked", 0) != 0;
    st.infoBarCorner = (corner >= 0 && corner < svui::Overlay::kInfoBarPositions) ? corner : 0;
    if (legacyDocked) st.infoBarCorner = 4;
    st.resizeWindowOnBrowse = svini::GetInt(L"View", L"ResizeWindowOnBrowseZoom", 0) != 0;
    st.maximizeIsFullscreen = svini::GetInt(L"View", L"MaximizeIsFullscreen", 0) != 0;
    // "Allow zoom past window": zooming out past fit-to-window. Migrate the
    // old AllowZoomBelow100 key if present.
    st.allowZoomBelow100 =
        svini::GetInt(L"View", L"AllowZoomPastWindow",
                      svini::GetInt(L"View", L"AllowZoomBelow100", 0)) != 0;
    st.allowMultipleInstances = svini::GetInt(L"View", L"AllowMultipleInstances", 0) != 0;
    st.alwaysOnTop = svini::GetInt(L"View", L"AlwaysOnTop", 0) != 0;
    // Neighbour prefetching (prev 2 / next 2); on by default.
    st.prefetchNeighbors = svini::GetInt(L"View", L"PrefetchNeighbors", 1) != 0;
    std::wstring gpu;
    svini::GetString(L"Graphics", L"GpuPreference", L"auto", gpu);
    st.gpuPreference = WideToUtf8(gpu);
}
// --selftest drives the real UI with synthetic clicks; those edits must not
// land in the user's settings file (a selftest run would otherwise leave the
// HDR steppers flipped and the app over-bright on the next launch).
static bool g_selftestNoPersist = false;

void SaveUiSettings(const svui::Settings& st) {
    if (g_selftestNoPersist) return;
    svini::Write(L"View", L"Theme", st.lightTheme ? L"Light" : L"Dark");
    svini::Write(L"View", L"ShowInfoBar", st.showInfoBar ? L"1" : L"0");
    svini::Write(L"View", L"InfoBarFontSize", std::to_wstring(st.infoBarFontPt));
    svini::Write(L"View", L"InfoBarCorner", std::to_wstring(st.infoBarCorner));
    svini::Write(L"View", L"ResizeWindowOnBrowseZoom", st.resizeWindowOnBrowse ? L"1" : L"0");
    svini::Write(L"View", L"MaximizeIsFullscreen", st.maximizeIsFullscreen ? L"1" : L"0");
    svini::Write(L"View", L"AllowZoomPastWindow", st.allowZoomBelow100 ? L"1" : L"0");
    svini::Write(L"View", L"AllowMultipleInstances", st.allowMultipleInstances ? L"1" : L"0");
    svini::Write(L"View", L"AlwaysOnTop", st.alwaysOnTop ? L"1" : L"0");
    svini::Write(L"View", L"PrefetchNeighbors", st.prefetchNeighbors ? L"1" : L"0");
    svini::Write(L"Graphics", L"GpuPreference", Utf8ToWide(st.gpuPreference));
}

// Build the GPU option list from the sysfs enumeration.
void PopulateGpuOptions(svui::Settings& st) {
    st.gpuOptions.clear();
    st.gpuOptions.push_back({"auto", "auto (integrated preferred)"});
    const auto gpus = svgpu::EnumerateGpus();
    const bool multi = gpus.size() > 1;
    for (const auto& g : gpus) {
        if (g.vendor == "unknown") continue;
        std::string label = g.vendor == "amd" ? "AMD" : (g.vendor == "intel" ? "Intel" : "NVIDIA");
        if (multi) label += g.integrated ? "  (integrated)" : "  (discrete)";
        st.gpuOptions.push_back({g.vendor, label});
    }
    st.gpuIndex = 0;
    for (size_t i = 0; i < st.gpuOptions.size(); ++i)
        if (st.gpuOptions[i].value == st.gpuPreference) st.gpuIndex = static_cast<int>(i);
}

// HDR-capable file extension (decided before the decode starts so the first
// pass is already HDR: otherwise a boot-time SDR decode is cancelled+joined
// and a second full HDR decode runs, delaying the SDR->HDR transition).
bool LooksHdrExt(const std::wstring& p) {
    const auto dot = p.find_last_of(L'.');
    if (dot == std::wstring::npos) return false;
    std::wstring e = p.substr(dot + 1);
    for (auto& ch : e) ch = static_cast<wchar_t>(std::towlower(ch));
    return e == L"jxl" || e == L"avif" || e == L"heic" || e == L"heif" ||
           e == L"hif" || e == L"png" || e == L"jpg" || e == L"jpeg" ||
           e == L"jpe" || e == L"jfif" || e == L"tif" || e == L"tiff" ||
           e == L"webp";
}

// Display HDR state straight from the desktop environment, via SDL's display
// properties (the Wayland/KWin output state). No subprocess: after SDL_Init it
// returns in microseconds, so it can be read BEFORE the first decode starts.
bool PrimaryDisplayHdrEnabled() {
    const SDL_DisplayID id = SDL_GetPrimaryDisplay();
    if (!id) return false;
    const SDL_PropertiesID props = SDL_GetDisplayProperties(id);
    if (!props) return false;
    return SDL_GetBooleanProperty(props, SDL_PROP_DISPLAY_HDR_ENABLED_BOOLEAN, false);
}

} // namespace

int main(int argc, char** argv) {
    g_t0 = std::chrono::steady_clock::now();
    g_loadT0 = g_t0;

    // --- 1. argv parse (no SDL, no heavy state) ----------------------------
    std::vector<std::string> files;
    bool forceHdr = false;
    bool selftest = false;
    bool forceNewInstance = false;
    for (int i = 1; i < argc; ++i) {
        if (std::strcmp(argv[i], "--boot-trace") == 0) g_trace = true;
        else if (std::strcmp(argv[i], "--hdr") == 0) forceHdr = true;
        else if (std::strcmp(argv[i], "--selftest") == 0) selftest = true;
        else if (std::strcmp(argv[i], "--new-instance") == 0) forceNewInstance = true;
        else files.emplace_back(argv[i]);
    }
    if (getenv("SV_BOOT_TRACE")) g_trace = true;
    if (g_trace) setenv("SV_BOOT_TRACE", "1", 1); // presenter trace too
    const bool noFile = files.empty(); // launch with a blank window
    Trace("argv parsed");

    // --- 2. single-instance handoff ---------------------------------------
    // Default: one instance. A second launch (with or without a file) hands
    // its path and the launcher's XDG_ACTIVATION_TOKEN to the running window,
    // which loads the file and raises itself (xdg_activation_v1, like tev's
    // glfwFocusWindow). Settings > Behaviour > "Allow multiple instances" or
    // --new-instance makes this process standalone instead.
    const std::string instanceName = "default";
    const bool allowMulti = forceNewInstance ||
                            svini::GetInt(L"View", L"AllowMultipleInstances", 0) != 0;
    // Payload: "<token>\n<path>" (token may be empty; path may be empty for a
    // bare launch that should only focus the running window).
    const char* actTok = std::getenv("XDG_ACTIVATION_TOKEN");
    std::string token = actTok ? actTok : "";
    token.erase(std::remove(token.begin(), token.end(), '\n'), token.end());
    if (!allowMulti && !selftest) {
        const std::string payload = token + "\n" + (noFile ? std::string() : files.front());
        if (svsi::SingleInstance::Send(instanceName, payload)) {
            Trace("handed off to running instance");
            return 0;
        }
        // No running instance: fall through and become the primary. A bare
        // launch with nothing running opens a blank window.
    }

    // --- 3. SDL init first: the display's HDR state comes from the desktop
    //        environment (SDL_PROP_DISPLAY_HDR_ENABLED_BOOLEAN) in
    //        microseconds, and it must be known before the decode starts (a
    //        wrong guess costs a whole re-decode). ---------------------------
    if (!SDL_Init(SDL_INIT_VIDEO | SDL_INIT_EVENTS)) {
        std::fprintf(stderr, "SDL_Init failed: %s\n", SDL_GetError());
        return 1;
    }
    Trace("SDL video init");
    const bool displayHdr = PrimaryDisplayHdrEnabled();
    Trace(displayHdr ? "display HDR on" : "display HDR off");

    // --- 4. kick the decode worker BEFORE window/GPU init -----------------
    std::wstring currentPath;
    BootPreloader& pre = BootPreloader::Instance();

    // --- progressive preview for slow (large JXL) decodes ------------------
    // Fed by libjxl's row callback from the SAME decode that produces the
    // final frame: no second decode, no extra thread pool. Preview snapshots
    // are ~256 px on the long side and laid out at the final image's size.
    Starview::LongJobPreview previewSink;
    bool loadingFrame = false;        // true until the full frame is shown
    bool previewShown = false;
    float loadProgress = 0.0f;
    uint64_t previewSerial = 0;

    // Progressive preview only pays off on big decodes: a small file's full
    // frame lands in well under the time a snapshot could help, so skip the
    // preview entirely and show the finished image (threshold 50 MiB).
    bool bootProgressive = true;
    constexpr uintmax_t kProgressiveMinBytes = 50ull * 1024 * 1024;
    // RAW gets the embedded-preview path even when the file is small: the full
    // LibRaw render (demosaic) takes ~0.5 s regardless of the file size, far
    // more than a 25 MB NEF's file size would predict.
    auto isRawExt = [&](const std::wstring& p) -> bool {
        const auto dot = p.find_last_of(L'.');
        if (dot == std::wstring::npos) return false;
        std::wstring e = p.substr(dot + 1);
        for (auto& ch : e) ch = static_cast<wchar_t>(std::towlower(ch));
        return e == L"nef" || e == L"nrw" || e == L"cr2" || e == L"cr3" ||
               e == L"crw" || e == L"arw" || e == L"srf" || e == L"sr2" ||
               e == L"dng" || e == L"orf" || e == L"rw2" || e == L"raw" ||
               e == L"raf" || e == L"rwl" || e == L"3fr" || e == L"iiq" ||
               e == L"erf" || e == L"mef" || e == L"mrw" || e == L"kdc" ||
               e == L"dcr" || e == L"mos" || e == L"x3f" || e == L"pef" ||
               e == L"srw" || e == L"r3d" || e == L"ptx" || e == L"cap" ||
               e == L"f4f" || e == L"fff" || e == L"gpr" || e == L"braw" ||
               e == L"nkd";
    };
    auto wantsProgressive = [&](const std::wstring& p) -> bool {
        if (p.empty()) return false;
        // RAW never uses the progressive row-callback preview: its pixels are
        // the sensor frame (unrotated, un-cropped) and would flash sideways.
        // RAW shows the embedded camera JPEG instead (see startEmbedPreview).
        if (isRawExt(p)) return false;
        std::error_code ec;
        const auto sz = fs::file_size(fs::path(p), ec);
        if (ec) return true; // unknown size: keep the safety net
        return sz >= kProgressiveMinBytes;
    };

    // --- RAW embedded preview (camera JPEG in the raw container) ----------
    // Same shape as the JXL row-callback sink: decode the embedded preview on
    // a detached thread while LibRaw renders the full raw; the UI polls
    // embedSnap and lays it out at the final image's dimensions, then the full
    // frame crossfades in (Presenter::UploadFrame keeps the preview texture).
    struct EmbedPreviewState {
        std::mutex mtx;
        std::vector<uint8_t> bgra;  // published snapshot (BGRA, stride*height)
        int w = 0, h = 0, stride = 0;
        int lw = 0, lh = 0;         // logical (final) layout dimensions
        bool ready = false;         // snapshot available to show
        bool shown = false;         // UI has picked it up already
        bool running = false;
    };
    auto embedPrev = std::make_shared<EmbedPreviewState>();
    auto startEmbedPreview = [&](const std::wstring& path, int logicalW, int logicalH) {
        {
            std::lock_guard<std::mutex> lk(embedPrev->mtx);
            embedPrev->bgra.clear();
            embedPrev->ready = embedPrev->shown = false;
        }
        if (!isRawExt(path)) return;
        embedPrev->running = true;
        // Detached: the state is a shared_ptr so the thread outliving this
        // scope (or the next load) can never touch a dangling object.
        std::thread([embedPrev, path, logicalW, logicalH]() {
            CImageLoader::EmbeddedPreview pv;
            const bool ok = CImageLoader::LoadRawEmbeddedPreview(path.c_str(), &pv);
            {
                std::lock_guard<std::mutex> lk(embedPrev->mtx);
                if (ok && !pv.bgra.empty()) {
                    embedPrev->bgra.swap(pv.bgra);
                    embedPrev->w = pv.width;
                    embedPrev->h = pv.height;
                    embedPrev->stride = pv.stride;
                    embedPrev->lw = logicalW;
                    embedPrev->lh = logicalH;
                    embedPrev->ready = true;
                }
                embedPrev->running = false;
            }
        }).detach();
    };

    // Reset the sink BEFORE pre.Start(): the decode thread initialises it from
    // the JXL basic info at the image-output callback, so the previous decode
    // must be cancelled and joined first.
    auto resetPreviewSink = [&]() {
        pre.Cancel();
        previewSink.Reset();
        previewSerial = 0;
        loadingFrame = false;
        previewShown = false;
        loadProgress = 0.0f;
        {
            std::lock_guard<std::mutex> lk(embedPrev->mtx);
            embedPrev->bgra.clear();
            embedPrev->ready = embedPrev->shown = false;
        }
    };
    CImageLoader::ImageHeaderInfo header{};
    bool haveHeader = false;
    bool bootHdr = false;
    if (!noFile) {
        currentPath = Utf8ToWide(files.front());
        // HDR-capable file on an HDR display: decode in HDR on the first pass
        // (no SDR pass, no re-decode). --hdr forces it regardless.
        bootHdr = forceHdr || (displayHdr && LooksHdrExt(currentPath));
        bootProgressive = wantsProgressive(currentPath);
        const bool bootRaw = isRawExt(currentPath);
        Trace(bootProgressive ? "progressive preview on (large file)"
                              : (bootRaw ? "raw embedded preview on"
                                         : "progressive preview off (small file)"));
        // RAW gets the sink only for its LibRaw progress hook (the loading
        // percentage); pumpPreview never reads snapshots for RAW files.
        pre.Start(currentPath, bootHdr, bootHdr ? -1.0f : 0.0f,
                  (bootProgressive || bootRaw) ? &previewSink : nullptr);
        Trace(bootHdr ? "decode worker started (HDR)" : "decode worker started");
        haveHeader = pre.GetHeader(header, 20);
        Trace(haveHeader ? "header ready" : "header timeout");
    } else {
        Trace("no image given (blank window)");
    }

    int winW = haveHeader && header.width > 0 ? header.width : 1280;
    int winH = haveHeader && header.height > 0 ? header.height : 800;
    // Visual size: 90/270 EXIF orientations display rotated.
    if (haveHeader && header.exifOrientation >= 5 && header.exifOrientation <= 8)
        std::swap(winW, winH);
    {
        SDL_Rect usable{};
        if (SDL_GetDisplayUsableBounds(SDL_GetPrimaryDisplay(), &usable)) {
            winW = std::min(winW, static_cast<int>(usable.w * 0.9f));
            winH = std::min(winH, static_cast<int>(usable.h * 0.9f));
        }
    }

    SDL_Window* window = SDL_CreateWindow("Starview", winW, winH,
                                          SDL_WINDOW_RESIZABLE | SDL_WINDOW_HIGH_PIXEL_DENSITY |
                                              SDL_WINDOW_BORDERLESS);
    if (!window) {
        std::fprintf(stderr, "SDL_CreateWindow failed: %s\n", SDL_GetError());
        SDL_Quit();
        return 1;
    }
    if (selftest) {
        SDL_SetWindowSize(window, 1280, 800);
        g_selftestNoPersist = true;
    }
    Trace("window created");

    // Borderless window: the overlay's top-right pill doubles as the drag
    // handle, the window's edge strips resize. The hit test is installed
    // right after creation (before the first present) so the titlebar-less
    // window is still movable from the start.
    SDL_SetWindowHitTest(window, SvHitTest, nullptr);

    svgpu::Presenter presenter;
    if (!presenter.Init(window, false)) {
        std::fprintf(stderr, "GPU presenter init failed: %s\n", SDL_GetError());
        SDL_DestroyWindow(window);
        SDL_Quit();
        return 1;
    }
    Trace(presenter.IsHdrAvailable() ? "GPU presenter ready (HDR available)"
                                     : "GPU presenter ready (SDR only)");
    // Orientation of the image whose pixels are actually on screen. It is
    // updated only together with a texture upload (never from a header peek):
    // re-orienting the *previous* image with the next file's header is the
    // "wrong rotation" flash while the new frame decodes.
    int curExifOrient = 1;
    if (haveHeader && header.exifOrientation >= 1 && header.exifOrientation <= 8)
        curExifOrient = header.exifOrientation;
    if (haveHeader && curExifOrient != 1)
        presenter.SetExifOrientation(curExifOrient);
    if (isRawExt(currentPath))
        startEmbedPreview(currentPath, haveHeader ? header.width : 0,
                          haveHeader ? header.height : 0);

    // --- UI state ----------------------------------------------------------
    svui::Settings st;
    LoadUiSettings(st);
    if (st.alwaysOnTop) SDL_SetWindowAlwaysOnTop(window, true);
    // First-run welcome: offered once, right after installation (recorded in
    // the ini so it never appears again). Skipped by --selftest, which drives
    // its own step list.
    if (!selftest && !svmime::AssociationsApplied() && svmime::DesktopFileInstalled()) {
        st.firstRun = true;
    }
#ifndef SV_VERSION
#define SV_VERSION "1.0.0"
#endif
    st.version = SV_VERSION;
    PopulateGpuOptions(st);
    svui::Overlay overlay;
    {
        int pw = 0, ph = 0;
        const float scale = ComputeUiScale(window, &pw, &ph);
        overlay.Resize(pw, ph, scale);
    }

    // SDL mouse coordinates are in window points; the overlay canvas is in
    // window pixels. Convert through the current scale so hits land exactly
    // under the pointer on HiDPI / fractional-scaled displays.
    auto toCanvasX = [&](float x) {
        int pw = 0, ph = 0, lw = 0, lh = 0;
        SDL_GetWindowSizeInPixels(window, &pw, &ph);
        SDL_GetWindowSize(window, &lw, &lh);
        const float k = (lw > 0) ? static_cast<float>(pw) / static_cast<float>(lw) : 1.0f;
        return x * k;
    };
    auto toCanvasY = [&](float y) {
        int pw = 0, ph = 0, lw = 0, lh = 0;
        SDL_GetWindowSizeInPixels(window, &pw, &ph);
        SDL_GetWindowSize(window, &lw, &lh);
        const float k = (lh > 0) ? static_cast<float>(ph) / static_cast<float>(lh) : 1.0f;
        return y * k;
    };

    // --- 5. first present (placeholder), then swap in the frame -----------
    presenter.Present();
    Trace("first present (placeholder)");

    CImageLoader::ImageMetadata meta;
    std::wstring loaderName;
    bool upgradeStarted = false;
    bool frameShown = false;
    // The boot decode already ran in HDR when bootHdr is set; otherwise fall
    // back to the post-init check (display turned HDR after we looked, or the
    // extension guess was wrong).
    upgradeStarted = bootHdr;
    if (!bootHdr && !currentPath.empty() && presenter.IsHdrAvailable() &&
        (forceHdr || LooksHdrExt(currentPath))) {
        resetPreviewSink();
        pre.Start(currentPath, /*preserveFloat=*/true, /*targetHdrHeadroomStops=*/-1.0f,
                  (wantsProgressive(currentPath) || isRawExt(currentPath)) ? &previewSink
                                                                          : nullptr);
        upgradeStarted = true;
        Trace("HDR first decode started");
        if (isRawExt(currentPath))
            startEmbedPreview(currentPath, haveHeader ? header.width : 0,
                              haveHeader ? header.height : 0);
    }
    uintmax_t curFileSize = haveHeader ? header.fileSize : 0;
    int curImgW = haveHeader ? header.width : 0;
    int curImgH = haveHeader ? header.height : 0;
    // Zoom cap: 400% (actual pixels x4). Single source of truth for the
    // wheel/key steps and the direct zoomTo() paths.
    constexpr float kMaxZoom = 4.0f;
    float zoom = 0.0f;          // 0 = fit
    float panX = 0.0f, panY = 0.0f;
    std::vector<fs::path> siblings;
    size_t siblingIdx = 0;
    NeighborPrefetcher prefetch;


    // --- animation playback state -----------------------------------------
    std::shared_ptr<IAnimationDecoder> animator;
    bool animPlaying = false;
    bool animEnabled = true;
    uint32_t animFrame = 0;
    uint32_t animTotal = 0;
    uint64_t animNextTick = 0;   // SDL_GetTicks() deadline for the next frame
    uint32_t animDelayMs = 100;

    // --- rename / context menu state --------------------------------------
    bool renaming = false;
    std::string renameText;
    std::string renameHint;
    int renameCursor = 0;
    bool menuOpen = false;
    float menuX = 0, menuY = 0;

    auto updateTitle = [&]() {
        if (currentPath.empty()) {
            SDL_SetWindowTitle(window, "Starview");
            return;
        }
        const std::wstring name = fs::path(currentPath).filename().wstring();
        SDL_SetWindowTitle(window, WideToUtf8(name).c_str());
    };
    updateTitle();

    auto refreshSiblingList = [&]() {
        if (currentPath.empty()) {
            siblings.clear();
            siblingIdx = 0;
            return;
        }
        siblings = ListSiblings(fs::path(currentPath));
        auto it = std::find(siblings.begin(), siblings.end(), fs::path(currentPath));
        siblingIdx = it == siblings.end() ? 0 : static_cast<size_t>(it - siblings.begin());
    };
    refreshSiblingList();
    // Arm the neighbour prefetcher with the boot image's siblings; it stays
    // on hold until that first frame is on screen (tryTakeFrame releases it).
    prefetch.SetHdrContext(presenter.IsHdrAvailable(), forceHdr);
    // Hold BEFORE arming: SetNeighbors wakes the worker and the initial
    // hold_ is false, so arming first lets it start decoding a neighbour
    // while the boot image is still decoding (slowed cold start ~30 ms).
    prefetch.SetHold(true);
    if (st.prefetchNeighbors) prefetch.SetNeighbors(siblings, siblingIdx);

    auto overlayInfo = [&]() {
        svui::OverlayInfo info;
        if (currentPath.empty()) {
            // Blank state: hint text instead of file details. Menu and rename
            // flags still have to be reported so the context menu (Settings /
            // Exit / Open with...) works before any image is loaded.
            info.fileName = "Starview";
            info.position = "Click to open an image  \xC2\xB7  Ctrl+O  \xC2\xB7  drop a file here";
            info.hasImage = false;
            info.menuOpen = menuOpen;
            info.menuX = menuX;
            info.menuY = menuY;
            return info;
        }
        info.fileName = WideToUtf8(fs::path(currentPath).filename().wstring());
        if (siblings.size() > 1) {
            char buf[48];
            std::snprintf(buf, sizeof buf, "%zu / %zu", siblingIdx + 1, siblings.size());
            info.position = buf;
        }
        if (curImgW > 0 && curImgH > 0) {
            // Displayed (visual) dimensions: swapped for 90/270 EXIF.
            const int o = curExifOrient;
            const bool swapWH = (o >= 5 && o <= 8);
            char buf[64];
            std::snprintf(buf, sizeof buf, "%d \xC3\x97 %d",
                          swapWH ? curImgH : curImgW, swapWH ? curImgW : curImgH);
            info.dimensions = buf;
        }
        info.fileSize = UnitSize(curFileSize);
        // effective zoom
        int pw = 0, ph = 0;
        SDL_GetWindowSizeInPixels(window, &pw, &ph);
        const float eff = zoom > 0.0f
                              ? zoom
                              : presenter.FitZoom(static_cast<uint32_t>(pw),
                                                  static_cast<uint32_t>(ph));
        char zbuf[24];
        std::snprintf(zbuf, sizeof zbuf, "%d%%", static_cast<int>(std::lround(eff * 100.0f)));
        // While a big file is still decoding, the zoom number would be
        // meaningless (it reflects the preview texture); the loading label
        // takes that slot instead.
        info.zoom = loadingFrame ? "" : zbuf;
        info.animated = animator != nullptr;
        info.playing = animPlaying;
        info.frameIndex = animFrame;
        info.totalFrames = animTotal;
        info.renaming = renaming;
        info.renameText = renameText;
        info.renameHint = renameHint;
        info.renameCursor = renameCursor;
        info.menuOpen = menuOpen;
        info.menuX = menuX;
        info.menuY = menuY;
        info.loading = loadingFrame;
        info.loadProgress = loadProgress;
        info.canNavigate = siblings.size() > 1;
        info.gainMapSplit = presenter.GainMapSplit() && presenter.HasGainMap();
        info.hasImage = true;
        return info;
    };

    // --- fullscreen chrome state ------------------------------------------
    // Fullscreen hides the info bar and the control pill. Moving the pointer
    // into their area reveals them; moving away hides them again. Windowed
    // mode always shows the chrome.
    bool fsState = (SDL_GetWindowFlags(window) & SDL_WINDOW_FULLSCREEN) != 0;
    bool maxState = (SDL_GetWindowFlags(window) & SDL_WINDOW_MAXIMIZED) != 0;
    auto refreshChrome = [&]() {
        const bool fs = (SDL_GetWindowFlags(window) & SDL_WINDOW_FULLSCREEN) != 0;
        maxState = (SDL_GetWindowFlags(window) & SDL_WINDOW_MAXIMIZED) != 0;
        if (fs != fsState) {
            fsState = fs;
            // Entering fullscreen hides the chrome right away (do not keep
            // whatever reveal state was left over from before); leaving shows it.
            overlay.chromeRevealed = !fs;
            overlay.SetDirty();
        }
        const bool revealed = !fsState || overlay.chromeRevealed;
        if (overlay.fullscreen != fsState || overlay.chromeRevealed != revealed ||
            overlay.maximized != (maxState || fsState)) {
            overlay.fullscreen = fsState;
            overlay.chromeRevealed = revealed;
            overlay.maximized = maxState || fsState;
            overlay.SetDirty();
        }
    };
    // Fullscreen: reveal the chrome while the pointer is over the info bar's
    // or the control pill's area, hide it again when the pointer leaves.
    auto updateChromeHover = [&](float cx, float cy) {
        if (!overlay.fullscreen) return;
        const bool over = overlay.MouseInChromeZone(cx, cy);
        if (over != overlay.chromeRevealed) {
            overlay.chromeRevealed = over;
            overlay.SetDirty();
        }
    };

    // Build the EXIF panel rows from the loader metadata (plus a direct
    // easyexif parse as a fallback for JPEGs when the loader left it empty).
    auto fillExifRows = [&]() {
        st.exifRows.clear();
        auto add = [&](const char* k, const std::string& v) {
            if (!v.empty()) st.exifRows.emplace_back(k, v);
        };
        easyexif::EXIFInfo ex;
        bool haveExif = false;
        if (!currentPath.empty()) {
            std::ifstream f(fs::path(currentPath), std::ios::binary);
            if (f) {
                std::vector<char> buf((std::istreambuf_iterator<char>(f)),
                                      std::istreambuf_iterator<char>());
                if (ex.parseFrom(reinterpret_cast<const unsigned char*>(buf.data()),
                                 static_cast<unsigned>(buf.size())) == 0)
                    haveExif = true;
            }
        }
        auto u = [](const std::wstring& w) -> std::string {
            return w.empty() ? std::string() : WideToUtf8(w);
        };
        auto w2s = [](const std::string& s) { return s; };
        add("File", WideToUtf8(fs::path(currentPath).filename().wstring()));
        add("Format", u(meta.Format));
        if (meta.FormatDetails.size()) add("Details", u(meta.FormatDetails));
        if (meta.Width > 0 && meta.Height > 0) {
            char db[48];
            std::snprintf(db, sizeof db, "%u \xC3\x97 %u", meta.Width, meta.Height);
            add("Dimensions", db);
        }
        if (meta.FileSize > 0) add("File size", UnitSize(meta.FileSize));
        if (haveExif) {
            add("Camera", w2s(ex.Make) + (ex.Make.empty() || ex.Model.empty() ? "" : " ") + w2s(ex.Model));
            add("Lens", ex.LensInfo.Model);
            add("Date taken", ex.DateTimeOriginal.empty() ? ex.DateTime : ex.DateTimeOriginal);
            if (ex.ISOSpeedRatings > 0) add("ISO", std::to_string(ex.ISOSpeedRatings));
            if (ex.ExposureTime > 0.0) {
                char b[32];
                if (ex.ExposureTime >= 1.0) std::snprintf(b, sizeof b, "%.1f s", ex.ExposureTime);
                else std::snprintf(b, sizeof b, "1/%d s", static_cast<int>(std::lround(1.0 / ex.ExposureTime)));
                add("Shutter", b);
            }
            if (ex.FNumber > 0.0) {
                char b[32]; std::snprintf(b, sizeof b, "f/%.1f", ex.FNumber); add("Aperture", b);
            }
            if (ex.FocalLength > 0.0) {
                char b[48]; std::snprintf(b, sizeof b, "%.0f mm", ex.FocalLength); add("Focal length", b);
            }
            if (std::fabs(ex.ExposureBiasValue) > 0.001) {
                char b[32]; std::snprintf(b, sizeof b, "%+.1f EV", ex.ExposureBiasValue); add("Exposure bias", b);
            }
            if (ex.Flash) add("Flash", (ex.Flash & 1) ? "On" : "Off");
            if (ex.ColorSpace == 1) add("Color space", "sRGB");
            else if (ex.ColorSpace == 2) add("Color space", "Adobe RGB");
            add("Software", ex.Software);
            if (ex.Orientation > 0) add("Orientation", std::to_string(ex.Orientation));
            if (ex.GeoLocation.Latitude != 0 || ex.GeoLocation.Longitude != 0) {
                char b[64];
                std::snprintf(b, sizeof b, "%.6f, %.6f", ex.GeoLocation.Latitude, ex.GeoLocation.Longitude);
                add("GPS", b);
            }
        } else {
            // Formats the direct JPEG-only parser cannot read: use the loader's
            // metadata (RAW / JXL / HEIF / WebP fill these via their decoders).
            if (!meta.Make.empty() || !meta.Model.empty())
                add("Camera", (u(meta.Make) + " " + u(meta.Model)));
            add("Lens", u(meta.Lens));
            add("Date taken", u(meta.Date));
            add("ISO", u(meta.ISO));
            add("Shutter", u(meta.Shutter));
            add("Aperture", u(meta.Aperture));
            add("Focal length", u(meta.Focal));
            add("Exposure bias", u(meta.ExposureBias));
            add("Flash", u(meta.Flash));
            add("Software", u(meta.Software));
            add("Color space", u(meta.ColorSpace));
            add("Orientation", meta.ExifOrientation > 0 ? std::to_string(meta.ExifOrientation) : "");
            if (meta.HasGPS) {
                char b[64];
                std::snprintf(b, sizeof b, "%.6f, %.6f", meta.Latitude, meta.Longitude);
                add("GPS", b);
            }
        }
        st.exifOpen = true;
        overlay.SetDirty();
    };
    auto openExifDialog = [&]() {
        st.exifOpen = true;
        fillExifRows();
    };

    auto pushOverlay = [&]() {
        if (overlay.Render(overlayInfo(), st, 0, 0)) {
            presenter.UploadOverlay(overlay.Pixels(), overlay.Width(), overlay.Height());
        }
    };

    auto startPreview = [&]() {
        // Small files (< 50 MiB) skip the progressive preview entirely: the
        // full frame lands before a snapshot would be worth showing, so just
        // wait for it (no loading bar, no sink polling). RAW always runs the
        // loading UI: it shows the embedded camera JPEG until LibRaw finishes.
        loadingFrame = wantsProgressive(currentPath) || isRawExt(currentPath);
        previewShown = false;
    };
    auto pumpPreview = [&]() {
        if (!loadingFrame) return;
        // Cap progress below 100%: the full frame is not on screen yet.
        constexpr float kPreviewCap = 0.95f;
        std::vector<uint8_t> bgra;
        int pw = 0, ph = 0;
        float prog = 0.0f;
        // RAW files never take the row-callback preview snapshots: those are
        // sensor-frame pixels (unrotated, un-cropped) and flash sideways before
        // the embedded camera JPEG / full LibRaw render. RAW only uses the
        // embedded preview + the LibRaw progress percentage.
        const bool rawFile = isRawExt(currentPath);
        if (!rawFile &&
            previewSink.TakeSnapshot(bgra, pw, ph, prog, &previewSerial)) {
            // Lay the preview out with the final image's dimensions so it sits
            // in exactly the same on-screen rect as the frame that replaces it.
            // The boot header parse can time out on big files; the sink's own
            // decoder dimensions are then the source of truth.
            const int lw = curImgW > 0 ? curImgW
                                       : previewSink.srcW.load(std::memory_order_relaxed);
            const int lh = curImgH > 0 ? curImgH
                                       : previewSink.srcH.load(std::memory_order_relaxed);
            if (lw > 0 && lh > 0 &&
                presenter.UploadBgra(bgra.data(), pw, ph, pw * 4, lw, lh,
                                     curExifOrient)) {
                previewShown = true;
                loadProgress = prog * kPreviewCap;
                overlay.SetDirty();
            }
        } else {
            // Progress only moves when a snapshot lands (~10 % steps); RAW
            // reports coarse stage progress from the LibRaw hook instead.
            const float sp = previewSink.stageProgress.load(std::memory_order_relaxed);
            const float snapProg = rawFile ? 0.0f : previewSink.progress;
            const float p = std::max(snapProg, sp) * kPreviewCap;
            if (p > loadProgress + 0.01f) {
                loadProgress = p;
                overlay.SetDirty();
            }
        }

        // RAW embedded camera JPEG: show it immediately (no demosaic), laid
        // out at the final render's dimensions so the full frame replaces it
        // in exactly the same rect, then crossfades in (Presenter::UploadFrame).
        if (!previewShown) {
            std::vector<uint8_t> bgra;
            int pw = 0, ph = 0, pstride = 0, lw = 0, lh = 0;
            {
                std::lock_guard<std::mutex> lk(embedPrev->mtx);
                if (embedPrev->ready && !embedPrev->shown) {
                    bgra = embedPrev->bgra;
                    pw = embedPrev->w;
                    ph = embedPrev->h;
                    pstride = embedPrev->stride;
                    lw = embedPrev->lw > 0 ? embedPrev->lw : curImgW;
                    lh = embedPrev->lh > 0 ? embedPrev->lh : curImgH;
                    embedPrev->shown = true;
                }
            }
            if (!bgra.empty() && pw > 0 && ph > 0 &&
                presenter.UploadBgra(bgra.data(), pw, ph, pstride, lw, lh,
                                     curExifOrient)) {
                Trace("raw embedded preview shown");
                previewShown = true;
                loadingFrame = true; // keep showing "Loading ..." until frame
                if (loadProgress < 0.02f) loadProgress = 0.02f;
                overlay.SetDirty();
            }
        }
    };

    auto tryTakeFrame = [&]() {
        if (currentPath.empty()) return;
        if (!pre.IsFrameReady()) return;
        auto frame = pre.TakeFrame(&meta, &loaderName, nullptr, 0);
        if (frame && presenter.UploadFrame(*frame)) {
            Trace(presenter.IsHdrActive() ? "HDR frame uploaded" : "frame uploaded");
            TraceLoad("frame uploaded");
            if (frame->exifOrientation >= 1 && frame->exifOrientation <= 8)
                curExifOrient = frame->exifOrientation;
            frameShown = true;
            loadingFrame = false;
            // The preview bytes live inside the full-frame decode now, so
            // there is no worker to stop: the last snapshot is simply faded
            // into the finished frame.
            if (st.exifOpen) fillExifRows(); // refresh the EXIF panel for the new file
            overlay.SetDirty();
            zoom = 0.0f;
            panX = panY = 0.0f;
            presenter.SetViewTransform(zoom, panX, panY);
            // Current image is on screen: start prefetching its neighbours.
            prefetch.SetHold(false);
            // animation hand-off
            if (frame->animator && frame->animator->IsAnimated()) {
                animator = frame->animator;
                animTotal = animator->GetTotalFrames();
                animFrame = 0;
                animDelayMs = frame->frameMeta.delayMs > 0 ? frame->frameMeta.delayMs : 100;
                animPlaying = animEnabled;
                animNextTick = SDL_GetTicks() + animDelayMs;
            } else {
                animator.reset();
                animPlaying = false;
                animTotal = 0;
                animFrame = 0;
            }
            overlay.SetDirty();
        }
        // HDR content on an HDR display: re-decode with native float output.
        if (!upgradeStarted && presenter.IsHdrAvailable() &&
            (forceHdr || LooksHdr(header.format))) {
            upgradeStarted = true;
            resetPreviewSink();
            pre.Start(currentPath, /*preserveFloat=*/true,
                      /*targetHdrHeadroomStops=*/-1.0f,
                      (wantsProgressive(currentPath) || isRawExt(currentPath))
                          ? &previewSink : nullptr);
            Trace("HDR upgrade decode started");
            if (isRawExt(currentPath)) startEmbedPreview(currentPath, curImgW, curImgH);
        }
    };

    // A prefetched neighbour is already decoded: upload it without touching
    // the decode worker (cancel it first so it doesn't fight the prefetcher).
    auto showPrefetched = [&]() -> bool {
        if (currentPath.empty()) return false;
        std::shared_ptr<RawImageFrame> frame;
        CImageLoader::ImageMetadata pm;
        std::wstring pl;
        if (!prefetch.Take(currentPath, &frame, &pm, &pl)) return false;
        if (!frame || !presenter.UploadFrame(*frame)) return false;
        Trace(presenter.IsHdrActive() ? "HDR prefetched frame uploaded"
                                      : "prefetched frame uploaded");
        TraceLoad("prefetched frame uploaded");
        meta = std::move(pm);
        loaderName = std::move(pl);
        if (frame->exifOrientation >= 1 && frame->exifOrientation <= 8)
            curExifOrient = frame->exifOrientation;
        frameShown = true;
        loadingFrame = false;
        // The prefetcher decoded with the same HDR decision as loadPath would
        // (HDR when available + HDR-capable format), so the post-upload HDR
        // upgrade check must not re-run and start another decode.
        upgradeStarted = true;
        if (st.exifOpen) fillExifRows();
        zoom = 0.0f;
        panX = panY = 0.0f;
        presenter.SetViewTransform(zoom, panX, panY);
        if (frame->animator && frame->animator->IsAnimated()) {
            animator = frame->animator;
            animTotal = animator->GetTotalFrames();
            animFrame = 0;
            animDelayMs = frame->frameMeta.delayMs > 0 ? frame->frameMeta.delayMs : 100;
            animPlaying = animEnabled;
            animNextTick = SDL_GetTicks() + animDelayMs;
        } else {
            animator.reset();
            animPlaying = false;
            animTotal = 0;
            animFrame = 0;
        }
        overlay.SetDirty();
        return true;
    };
    startPreview();
    tryTakeFrame();
    pushOverlay();

    // --- 6. event loop -----------------------------------------------------
    svsi::SingleInstance ipc;
    const bool primary = !allowMulti && ipc.Listen(instanceName);
    Trace(primary ? "single-instance socket bound"
                  : (allowMulti ? "multiple instances allowed (no socket)"
                                : "single-instance socket busy"));

    auto loadPath = [&](const std::string& path) {
        currentPath = Utf8ToWide(path);
        frameShown = false; // a new image is pending (set true when uploaded)
        g_loadT0 = std::chrono::steady_clock::now();
        TraceLoad(std::string("load start " +
                              WideToUtf8(fs::path(currentPath).filename().wstring()))
                      .c_str());
        updateTitle();
        refreshSiblingList();
        // Neighbour prefetch: decode the ±2 siblings in the background once
        // the current image is on screen; paused until then so it never
        // competes with the load the user is waiting for.
        prefetch.SetHdrContext(presenter.IsHdrAvailable(), forceHdr);
        // Take the prefetched frame BEFORE SetNeighbors prunes the cache (the
        // file we just navigated to is no longer a "neighbour" of itself).
        const bool wasPrefetched = showPrefetched();
        if (wasPrefetched) {
            // Already decoded: cancel the old decode worker and show it now.
            resetPreviewSink();
            prefetch.SetHold(false);
            if (st.prefetchNeighbors) prefetch.SetNeighbors(siblings, siblingIdx);
            zoom = 0.0f;
            panX = panY = 0.0f;
            presenter.SetViewTransform(zoom, panX, panY);
            overlay.SetDirty();
            return;
        }
        // Hold the prefetcher first (cancels any in-flight neighbour decode),
        // then point it at the new neighbourhood; tryTakeFrame releases it.
        prefetch.SetHold(true);
        prefetch.WaitIdle(); // never decode concurrently with the prefetcher
        if (st.prefetchNeighbors) prefetch.SetNeighbors(siblings, siblingIdx);
        // HDR-capable formats decode directly in HDR when the display supports
        // it, so no second (SDR) pass delays the colour transition.
        const bool hdrDecode = (forceHdr || (presenter.IsHdrAvailable() &&
                                              LooksHdrExt(currentPath)));
        upgradeStarted = hdrDecode;
        resetPreviewSink();
        const bool prog = wantsProgressive(currentPath) || isRawExt(currentPath);
        pre.Start(currentPath, hdrDecode, hdrDecode ? -1.0f : 0.0f,
                  prog ? &previewSink : nullptr);
        // Final image dimensions: layout target for the progressive preview.
        {
            CImageLoader::ImageHeaderInfo h{};
            if (pre.GetHeader(h, 20) && h.width > 0 && h.height > 0) {
                curImgW = h.width;
                curImgH = h.height;
                curFileSize = h.fileSize;
                curExifOrient = (h.exifOrientation >= 1 && h.exifOrientation <= 8)
                                    ? h.exifOrientation : 1;
            } else {
                curImgW = curImgH = 0;
                curFileSize = 0;
                curExifOrient = 1;
            }
        }
        if (isRawExt(currentPath)) startEmbedPreview(currentPath, curImgW, curImgH);
        presenter.ClearPreviewTransition();
        startPreview();
        if (st.resizeWindowOnBrowse) {
            CImageLoader::ImageHeaderInfo h{};
            if (pre.GetHeader(h, 20) && h.width > 0 && h.height > 0) {
                SDL_Rect usable{};
                int w = h.width, ht = h.height;
                if (h.exifOrientation >= 5 && h.exifOrientation <= 8) std::swap(w, ht);
                if (SDL_GetDisplayUsableBounds(SDL_GetPrimaryDisplay(), &usable)) {
                    w = std::min(w, static_cast<int>(usable.w * 0.9f));
                    ht = std::min(ht, static_cast<int>(usable.h * 0.9f));
                }
                SDL_SetWindowSize(window, w, ht);
            }
        }
        zoom = 0.0f;
        panX = panY = 0.0f;
        presenter.SetViewTransform(zoom, panX, panY);
        overlay.SetDirty();
    };

    // change the GPU preference and persist it; takes effect next launch
    auto applyGpuIndex = [&](int newIndex) {
        if (newIndex < 0) newIndex = static_cast<int>(st.gpuOptions.size()) - 1;
        if (st.gpuOptions.empty()) return;
        newIndex %= static_cast<int>(st.gpuOptions.size());
        st.gpuIndex = newIndex;
        st.gpuPreference = st.gpuOptions[newIndex].value;
        SaveUiSettings(st);
        overlay.SetDirty();
    };

    auto panBy = [&](float dx, float dy) {
        int pw = 0, ph = 0;
        SDL_GetWindowSizeInPixels(window, &pw, &ph);
        const float eff = zoom > 0.0f ? zoom
                                      : presenter.FitZoom(static_cast<uint32_t>(pw),
                                                          static_cast<uint32_t>(ph));
        // Below 100% the image is centred and cannot be panned.
        if (eff < 1.0f) return;
        const float dw = presenter.ImageWidth() * eff;
        const float dh = presenter.ImageHeight() * eff;
        if (dw <= pw && dh <= ph) return;
        const float maxX = std::max(0.0f, (dw - pw) * 0.5f);
        const float maxY = std::max(0.0f, (dh - ph) * 0.5f);
        panX = std::clamp(panX + dx, -maxX, maxX);
        panY = std::clamp(panY + dy, -maxY, maxY);
        presenter.SetViewTransform(zoom, panX, panY);
        overlay.SetDirty();
    };

    auto zoomStep = [&](int dir, float mouseX, float mouseY) {
        int pw = 0, ph = 0;
        SDL_GetWindowSizeInPixels(window, &pw, &ph);
        const float fit = presenter.FitZoom(static_cast<uint32_t>(pw), static_cast<uint32_t>(ph));
        const float cur = zoom > 0.0f ? zoom : fit;
        const float kStep = 1.25f;
        float next = cur * (dir > 0 ? kStep : 1.0f / kStep);
        // Snap to 100% (actual size) when a step crosses it.
        if ((cur - 1.0f) * (next - 1.0f) < 0.0f) next = 1.0f;
        // Snap to "fit to window" too (the fit view is the natural stop when
        // zooming out of a large image; 1.0 only for images smaller than the
        // window, where fit == 100% anyway).
        if (fit < 0.999f && (cur - fit) * (next - fit) < 0.0f) next = fit;
        // Default floor is fit-to-window: zooming out stops when the image
        // exactly fills the window (not at literal 100%). With "Allow zoom
        // past window" on the floor drops to 5%.
        const float floorZoom = st.allowZoomBelow100 ? 0.05f : fit;
        if (next < floorZoom) {
            if (cur <= floorZoom + 1e-4f) return; // already at the floor
            next = floorZoom;
        }
        if (next > kMaxZoom) {
            if (cur >= kMaxZoom - 1e-4f) return; // already at the cap
            next = kMaxZoom;
        }
        next = std::clamp(next, 0.05f, kMaxZoom);
        if (std::fabs(next - cur) < 1e-4f) return;
        zoom = next;
        if (next < 1.0f) {
            // Below 100%: centre the image.
            panX = panY = 0.0f;
        } else {
            // Keep the point under the cursor stationary.
            const float cx = pw * 0.5f + panX, cy = ph * 0.5f + panY;
            const float u = (mouseX - cx) / cur, v = (mouseY - cy) / cur;
            panX = mouseX - u * next - pw * 0.5f;
            panY = mouseY - v * next - ph * 0.5f;
        }
        presenter.SetViewTransform(zoom, panX, panY);
        overlay.SetDirty();
    };

    auto zoomTo = [&](float target) {
        zoom = std::clamp(target, 0.0f, kMaxZoom); // 0 = fit
        panX = panY = 0.0f;
        presenter.SetViewTransform(zoom, panX, panY);
        overlay.SetDirty();
    };

    // --- animation helpers -------------------------------------------------
    auto applyAnimFrame = [&](std::shared_ptr<RawImageFrame> fr) {
        if (!fr || !fr->pixels) return false;
        if (!presenter.UploadFrame(*fr)) return false;
        animDelayMs = fr->frameMeta.delayMs > 0 ? fr->frameMeta.delayMs : 100;
        animNextTick = SDL_GetTicks() + animDelayMs;
        overlay.SetDirty();
        return true;
    };
    auto animStep = [&](int dir) {
        if (!animator) return;
        std::shared_ptr<RawImageFrame> fr;
        if (dir > 0) {
            fr = animator->GetNextFrame();
            if (!fr || !fr->pixels) {
                fr = animator->SeekToFrame(0); // loop
                animFrame = 0;
            } else {
                animFrame = (animFrame + 1) % std::max(1u, animTotal);
            }
        } else {
            const uint32_t target = (animFrame + std::max(1u, animTotal) - 1) % std::max(1u, animTotal);
            fr = animator->SeekToFrame(target);
            animFrame = target;
        }
        if (applyAnimFrame(fr)) {
            if (fr && fr->frameMeta.index != animFrame && dir > 0)
                animFrame = fr->frameMeta.index;
        }
        overlay.SetDirty();
    };
    auto animSeek = [&](float frac) {
        if (!animator || animTotal == 0) return;
        frac = std::clamp(frac, 0.0f, 1.0f);
        const uint32_t target = static_cast<uint32_t>(std::lround(frac * (animTotal - 1)));
        auto fr = animator->SeekToFrame(target);
        animFrame = target;
        applyAnimFrame(fr);
        overlay.SetDirty();
    };

    // --- rename helpers ----------------------------------------------------
    auto sanitizeRename = [](const std::string& in) -> std::string {
        std::string out;
        for (unsigned char c : in) {
            if (c == '/' || c == '\0' || c < 0x20) continue;
            out.push_back(static_cast<char>(c));
        }
        return out;
    };
    auto renameBegin = [&]() {
        renaming = true;
        renameHint.clear();
        renameText = WideToUtf8(fs::path(currentPath).filename().wstring());
        // select the stem: caret at the extension dot (or end)
        const size_t dot = renameText.rfind('.');
        renameCursor = dot == std::string::npos ? static_cast<int>(renameText.size())
                                                : static_cast<int>(dot);
        overlay.SetDirty();
    };
    auto renameCommit = [&]() {
        if (!renaming) return;
        const std::string name = sanitizeRename(renameText);
        if (name.empty() || name == "." || name == "..") {
            renameHint = "Invalid file name";
            overlay.SetDirty();
            return;
        }
        const fs::path oldPath(currentPath);
        const fs::path newPath = oldPath.parent_path() / fs::path(name);
        if (newPath == oldPath) { renaming = false; overlay.SetDirty(); return; }
        std::error_code ec;
        if (fs::exists(newPath, ec)) {
            renameHint = "A file with that name already exists";
            overlay.SetDirty();
            return;
        }
        fs::rename(oldPath, newPath, ec);
        if (ec) {
            renameHint = "Rename failed: " + ec.message();
            overlay.SetDirty();
            return;
        }
        currentPath = newPath.wstring();
        renaming = false;
        renameHint.clear();
        updateTitle();
        refreshSiblingList();
        overlay.SetDirty();
    };

    // Result of the SDL file dialog (set from its callback on the same thread).
    std::pair<int*, std::string*> openDialogResult{};
    int openDialogDone = 0;
    std::string openDialogPath;
    openDialogResult = {&openDialogDone, &openDialogPath};
    // Open-with dialog (Ctrl+O and the context menu "Open with...").
    auto openFileDialog = [&]() {
        static const SDL_DialogFileFilter kFilters[] = {
            {"Images", "png;jpg;jpeg;jxl;avif;webp;gif;bmp;tif;tiff;heic;ico;qoi;tga;ppm;pgm;pbm;pnm;wbmp;nef;nrw;cr2;cr3;crw;arw;srf;sr2;orf;rw2;raf;pef;dng;dcr;kdc;mrw;srw;x3f"},
            {"All files", "*"},
        };
        SDL_ShowOpenFileDialog(
            [](void* userdata, const char* const* files, int filter) {
                (void)filter;
                auto* self = static_cast<std::pair<int*, std::string*>*>(userdata);
                if (files && files[0]) {
                    self->second->assign(files[0]);
                    *self->first = 1; // request load on the next frame
                }
            },
            &openDialogResult, window, kFilters, 2, nullptr, false);
    };

    bool running = true;
    // Held-key navigation coalescing: direction (+1 next, -1 prev) and the
    // tick until which repeats keep the key "held".
    int navHeldDir = 0;
    uint64_t navHeldUntil = 0;
    // Trash the current file, then move on to the next sibling (or quit).
    auto trashCurrent = [&]() {
        std::wstring err;
        if (!svfileops::MoveToTrash(currentPath, &err)) {
            renameHint = err.empty() ? "Could not move to trash" : WideToUtf8(err);
            overlay.SetDirty();
            return;
        }
        const fs::path oldPath(currentPath);
        auto list = ListSiblings(oldPath);
        list.erase(std::remove(list.begin(), list.end(), oldPath), list.end());
        if (list.empty()) {
            running = false;
            return;
        }
        loadPath(list.front().string());
    };

    // --- self-test: drive the overlay with real SDL events -----------------
    // Each step pushes a synthetic key/mouse event through the same queue the
    // window uses, so the hit-test and click handlers are exercised end to end.
    struct SelfTestStep {
        const char* what;
        svui::Hit hit; // Hit::None for a key press / text input
        SDL_Keycode key;
        SDL_Keymod mod;
        const char* text = nullptr;
        Uint8 mouseButton = SDL_BUTTON_LEFT;
        bool keyRepeat = false; // key-down with repeat=1 (held key)
    };
    const SelfTestStep kSteps[] = {
        {"open settings (Ctrl+,)", svui::Hit::None, SDLK_COMMA, SDL_KMOD_CTRL},
        {"click Theme", svui::Hit::RowTheme, 0, SDL_KMOD_NONE},
        {"click Show info bar", svui::Hit::RowInfoBar, 0, SDL_KMOD_NONE},
        {"click text size +", svui::Hit::RowFontInc, 0, SDL_KMOD_NONE},
        {"info bar position >", svui::Hit::RowInfoCornerNext, 0, SDL_KMOD_NONE},
        {"info bar position >", svui::Hit::RowInfoCornerNext, 0, SDL_KMOD_NONE},
        {"info bar position >", svui::Hit::RowInfoCornerNext, 0, SDL_KMOD_NONE},
        {"info bar position >", svui::Hit::RowInfoCornerNext, 0, SDL_KMOD_NONE},
        {"info bar position > (below)", svui::Hit::RowInfoCornerNext, 0, SDL_KMOD_NONE},
        {"click Graphics card >", svui::Hit::RowGpuNext, 0, SDL_KMOD_NONE},
        {"click Behaviour tab", svui::Hit::SettingsTabBehaviour, 0, SDL_KMOD_NONE},
        {"click Allow zoom past window", svui::Hit::RowZoomBelow100, 0, SDL_KMOD_NONE},
        {"click Allow zoom past window again", svui::Hit::RowZoomBelow100, 0, SDL_KMOD_NONE},
        {"click Allow multiple instances", svui::Hit::RowAllowMultiInstance, 0, SDL_KMOD_NONE},
        {"click Allow multiple instances again", svui::Hit::RowAllowMultiInstance, 0, SDL_KMOD_NONE},
        {"click Always on top", svui::Hit::RowAlwaysOnTop, 0, SDL_KMOD_NONE},
        {"click Always on top again", svui::Hit::RowAlwaysOnTop, 0, SDL_KMOD_NONE},
        {"click Prefetch neighbouring images", svui::Hit::RowPrefetchNeighbors, 0, SDL_KMOD_NONE},
        {"click Prefetch neighbouring images again", svui::Hit::RowPrefetchNeighbors, 0, SDL_KMOD_NONE},
        {"click Set as default viewer", svui::Hit::RowSetDefaultViewer, 0, SDL_KMOD_NONE},
        {"click About", svui::Hit::RowAbout, 0, SDL_KMOD_NONE},
        {"close About", svui::Hit::AboutOk, 0, SDL_KMOD_NONE},
        {"click Visual tab", svui::Hit::SettingsTabVisual, 0, SDL_KMOD_NONE},
        {"close settings", svui::Hit::SettingsClose, 0, SDL_KMOD_NONE},
        {"zoom in (W)", svui::Hit::None, SDLK_W, SDL_KMOD_NONE},
        {"zoom in (W)", svui::Hit::None, SDLK_W, SDL_KMOD_NONE},
        {"zoom out (S) snaps to 100%", svui::Hit::None, SDLK_S, SDL_KMOD_NONE},
        {"zoom out at fit (blocked by default)", svui::Hit::None, SDLK_S, SDL_KMOD_NONE},
        {"zoom out (only when allowed)", svui::Hit::None, SDLK_S, SDL_KMOD_NONE},
        {"press R (rename)", svui::Hit::None, SDLK_R, SDL_KMOD_NONE},
        {"type x in rename box", svui::Hit::None, 0, SDL_KMOD_NONE, "x"},
        {"commit rename (Enter)", svui::Hit::None, SDLK_RETURN, SDL_KMOD_NONE},
        {"press H (gain-map A/B split)", svui::Hit::None, SDLK_H, SDL_KMOD_NONE},
        {"click NextFrame", svui::Hit::NextFrame, 0, SDL_KMOD_NONE},
        {"click PlayPause", svui::Hit::PlayPause, 0, SDL_KMOD_NONE},
        {"click left edge (previous image)", svui::Hit::NavPrev, 0, SDL_KMOD_NONE},
        {"click right edge (next image)", svui::Hit::NavNext, 0, SDL_KMOD_NONE},
        {"right-click (context menu)", svui::Hit::None, 0, SDL_KMOD_NONE, nullptr,
         SDL_BUTTON_RIGHT},
        {"click Show EXIF info (opens panel)", svui::Hit::MenuExif, 0, SDL_KMOD_NONE},
        {"right-click (context menu)", svui::Hit::None, 0, SDL_KMOD_NONE, nullptr,
         SDL_BUTTON_RIGHT},
        {"click Show EXIF info (toggles panel off)", svui::Hit::MenuExif, 0, SDL_KMOD_NONE},
        // Held-key repeat: a key-down with repeat=1 must NOT load immediately
        // (it only arms the coalesce timer; the frame would be re-decoded on
        // every repeat otherwise).
        {"press Right (report shows file unchanged)", svui::Hit::None, SDLK_RIGHT, SDL_KMOD_NONE,
         nullptr, SDL_BUTTON_LEFT, true},
    };
    size_t selftestStep = 0;
    int selftestFrames = 0;
    const SDL_WindowID winId = SDL_GetWindowID(window);
    auto selftestPush = [&](const SelfTestStep& step) {
        SDL_Event e{};
        if (step.text) {
            e.type = SDL_EVENT_TEXT_INPUT;
            e.text.windowID = winId;
            e.text.text = step.text;
            SDL_PushEvent(&e);
            return;
        }
        if (step.hit == svui::Hit::None && step.mouseButton == SDL_BUTTON_RIGHT) {
            // right-click in the middle of the image area opens the menu
            int pw = 0, ph = 0, lw = 0, lh = 0;
            SDL_GetWindowSizeInPixels(window, &pw, &ph);
            SDL_GetWindowSize(window, &lw, &lh);
            const float wx = overlay.Width() * 0.5f * (pw > 0 ? (float)lw / pw : 1.0f);
            const float wy = overlay.Height() * 0.5f * (ph > 0 ? (float)lh / ph : 1.0f);
            e.type = SDL_EVENT_MOUSE_BUTTON_DOWN;
            e.button.windowID = winId;
            e.button.button = SDL_BUTTON_RIGHT;
            e.button.x = wx;
            e.button.y = wy;
            SDL_PushEvent(&e);
            e = SDL_Event{};
            e.type = SDL_EVENT_MOUSE_BUTTON_UP;
            e.button.windowID = winId;
            e.button.button = SDL_BUTTON_RIGHT;
            e.button.x = wx;
            e.button.y = wy;
            SDL_PushEvent(&e);
            return;
        }
        if (step.hit == svui::Hit::None) {
            e.type = SDL_EVENT_KEY_DOWN;
            e.key.windowID = winId;
            e.key.key = step.key;
            e.key.mod = step.mod;
            e.key.repeat = step.keyRepeat;
            SDL_PushEvent(&e);
            e.type = SDL_EVENT_KEY_UP;
            SDL_PushEvent(&e);
            return;
        }
        float cx = 0, cy = 0;
        if (!overlay.HitCenter(step.hit, &cx, &cy)) {
            std::fprintf(stderr, "[selftest] %s: hit target not present\n", step.what);
            return;
        }
        // SDL events carry window points, not canvas pixels: convert back.
        int pw = 0, ph = 0, lw = 0, lh = 0;
        SDL_GetWindowSizeInPixels(window, &pw, &ph);
        SDL_GetWindowSize(window, &lw, &lh);
        const float kx = (pw > 0) ? static_cast<float>(lw) / static_cast<float>(pw) : 1.0f;
        const float ky = (ph > 0) ? static_cast<float>(lh) / static_cast<float>(ph) : 1.0f;
        const float wx = cx * kx, wy = cy * ky;
        e.type = SDL_EVENT_MOUSE_MOTION;
        e.motion.windowID = winId;
        e.motion.x = wx;
        e.motion.y = wy;
        SDL_PushEvent(&e);
        e = SDL_Event{};
        e.type = SDL_EVENT_MOUSE_BUTTON_DOWN;
        e.button.windowID = winId;
        e.button.button = SDL_BUTTON_LEFT;
        e.button.x = wx;
        e.button.y = wy;
        SDL_PushEvent(&e);
        e = SDL_Event{};
        e.type = SDL_EVENT_MOUSE_BUTTON_UP;
        e.button.windowID = winId;
        e.button.button = SDL_BUTTON_LEFT;
        e.button.x = wx;
        e.button.y = wy;
        SDL_PushEvent(&e);
    };
    auto effZoom = [&]() {
        int pw = 0, ph = 0;
        SDL_GetWindowSizeInPixels(window, &pw, &ph);
        return zoom > 0.0f ? zoom
                           : presenter.FitZoom(static_cast<uint32_t>(pw),
                                               static_cast<uint32_t>(ph));
    };
    auto effFit = [&]() {
        int pw = 0, ph = 0;
        SDL_GetWindowSizeInPixels(window, &pw, &ph);
        return presenter.FitZoom(static_cast<uint32_t>(pw), static_cast<uint32_t>(ph));
    };
    auto selftestReport = [&](const char* label) {
        std::fprintf(stderr,
                     "[selftest] %s: open=%d tab=%d light=%d infoBar=%d corner=%d fontPt=%d gpu=%s(%d) zoom=%d%% pan=%.1f,%.1f zoomUnder=%d about=%d rename=%d text=\"%s\" menu=%d anim=%d playing=%d frame=%u/%u split=%d img=%dx%d fit=%.3f file=%s\n",
                     label, st.settingsOpen ? 1 : 0, st.tab, st.lightTheme ? 1 : 0,
                     st.showInfoBar ? 1 : 0, st.infoBarCorner, st.infoBarFontPt,
                     st.gpuPreference.c_str(), st.gpuIndex,
                     (int)std::lround(effZoom() * 100.0f), panX, panY,
                     st.allowZoomBelow100 ? 1 : 0, st.aboutOpen ? 1 : 0, renaming ? 1 : 0,
                     renameText.c_str(), menuOpen ? 1 : 0, animator ? 1 : 0,
                     animPlaying ? 1 : 0, animFrame, animTotal,
                     presenter.GainMapSplit() ? 1 : 0,
                     presenter.ImageWidth(), presenter.ImageHeight(), effFit(),
                     WideToUtf8(fs::path(currentPath).filename().wstring()).c_str());
        std::fprintf(stderr, "[selftest]   defaultViewer=\"%s\"\n",
                     st.defaultViewerResult.c_str());
    };

    // Debug hook: start with the gain-map A/B split already on.
    if (const char* splitEnv = std::getenv("SV_GAINMAP_SPLIT")) {
        if (splitEnv[0] == '1') presenter.SetGainMapSplit(true);
    }

    SDL_StartTextInput(window);
    bool dragging = false;
    bool dragMoved = false;
    float dragStartX = 0, dragStartY = 0, dragLastX = 0, dragLastY = 0;

    while (running) {
        // The zoom steps depend on FitZoom(), so wait for the first real frame
        // to be uploaded before starting (the event pump keeps running).
        if (selftest && selftestStep <= std::size(kSteps) &&
            (presenter.ImageWidth() > 0 || selftestStep > 0)) {
            // give each step a couple of frames so the overlay re-renders
            if (selftestFrames == 0 && selftestStep > 0)
                selftestReport(kSteps[selftestStep - 1].what);
            if (++selftestFrames >= 4) {
                selftestFrames = 0;
                if (selftestStep == std::size(kSteps)) {
                    selftestReport("final");
                    running = false;
                } else {
                    selftestPush(kSteps[selftestStep]);
                    ++selftestStep;
                }
            }
        }
        SDL_Event ev;
        while (SDL_PollEvent(&ev)) {
            switch (ev.type) {
                case SDL_EVENT_QUIT:
                    running = false;
                    break;
                case SDL_EVENT_WINDOW_PIXEL_SIZE_CHANGED: {
                    int pw = 0, ph = 0;
                    const float scale = ComputeUiScale(window, &pw, &ph);
                    if (pw > 0 && ph > 0) {
                        overlay.Resize(pw, ph, scale);
                        presenter.SetViewTransform(zoom, panX, panY);
                        overlay.SetDirty();
                    }
                    break;
                }
                case SDL_EVENT_WINDOW_HDR_STATE_CHANGED:
                    presenter.OnHdrStateChanged();
                    overlay.SetDirty();
                    break;
                case SDL_EVENT_WINDOW_ENTER_FULLSCREEN:
                case SDL_EVENT_WINDOW_LEAVE_FULLSCREEN:
                case SDL_EVENT_WINDOW_MAXIMIZED:
                case SDL_EVENT_WINDOW_RESTORED:
                    refreshChrome();
                    break;
                case SDL_EVENT_FINGER_DOWN:
                    // Touch has no hover: a tap does nothing special; the
                    // chrome is only revealed by the pointer hovering over it.
                    break;
                case SDL_EVENT_WINDOW_MOUSE_LEAVE:
                    if (overlay.fullscreen && overlay.chromeRevealed) {
                        overlay.chromeRevealed = false;
                        overlay.SetDirty();
                    }
                    break;
                case SDL_EVENT_MOUSE_MOTION: {
                    const float mx = toCanvasX(ev.motion.x);
                    const float my = toCanvasY(ev.motion.y);
                    overlay.SetMouse(mx, my);
                    updateChromeHover(mx, my);
                    if (dragging) {
                        panBy(mx - dragLastX, my - dragLastY);
                        dragLastX = mx;
                        dragLastY = my;
                        if (std::fabs(mx - dragStartX) + std::fabs(my - dragStartY) > 3.0f)
                            dragMoved = true;
                    }
                    break;
                }
                case SDL_EVENT_MOUSE_BUTTON_DOWN: {
                    const float mx = toCanvasX(ev.button.x);
                    const float my = toCanvasY(ev.button.y);
                    overlay.SetMouse(mx, my);
                    {
                        // Fullscreen: hovering into the chrome zone reveals it.
                        // A click that just revealed the chrome is swallowed so
                        // it does not also pan or toggle fullscreen.
                        const bool wasChrome = overlay.chromeRevealed;
                        updateChromeHover(mx, my);
                        if (overlay.fullscreen && overlay.chromeRevealed && !wasChrome) {
                            break;
                        }
                    }
                    if (ev.button.button == SDL_BUTTON_LEFT) {
                        // Double-click toggles fullscreen (when not on a UI control).
                        // SDL keeps counting clicks while the user clicks fast at
                        // the same spot (2, 3, 4, ...): every second click of a
                        // burst toggles, so repeated clicking keeps working.
                        if (ev.button.clicks >= 2 && (ev.button.clicks % 2) == 0 &&
                            overlay.Test(mx, my) == svui::Hit::None &&
                            !st.settingsOpen && !st.firstRun && !renaming && !menuOpen) {
                            const bool fs = (SDL_GetWindowFlags(window) & SDL_WINDOW_FULLSCREEN) != 0;
                            SDL_SetWindowFullscreen(window, !fs);
                            break;
                        }
                        svui::Hit hit = overlay.Test(mx, my);
                        switch (hit) {
                            case svui::Hit::WindowClose:
                                running = false;
                                break;
                            case svui::Hit::WindowMaximize: {
                                const bool fs = (SDL_GetWindowFlags(window) & SDL_WINDOW_FULLSCREEN) != 0;
                                if (st.maximizeIsFullscreen) {
                                    SDL_SetWindowFullscreen(window, !fs);
                                } else if (fs) {
                                    SDL_SetWindowFullscreen(window, false);
                                } else if (SDL_GetWindowFlags(window) & SDL_WINDOW_MAXIMIZED) {
                                    SDL_RestoreWindow(window);
                                } else {
                                    SDL_MaximizeWindow(window);
                                }
                                break;
                            }
                            case svui::Hit::WindowMinimize:
                                SDL_MinimizeWindow(window);
                                break;
                            case svui::Hit::ControlBar:
                                // The pill background is a window drag handle:
                                // the compositor moves the window via the hit
                                // test, so just swallow the click (no pan).
                                break;
                            case svui::Hit::ExifPanel:
                                // Persistent EXIF panel: swallow clicks (no pan,
                                // no edge navigation).
                                break;
                            case svui::Hit::NavPrev:
                            case svui::Hit::NavNext: {
                                // Click / touch on the left or right edge steps
                                // to the previous / next image in the folder.
                                auto list = ListSiblings(fs::path(currentPath));
                                if (list.size() > 1) {
                                    auto it = std::find(list.begin(), list.end(), fs::path(currentPath));
                                    long idx = it == list.end() ? 0 : (it - list.begin());
                                    const bool next = (hit == svui::Hit::NavNext);
                                    idx = (idx + (next ? 1 : -1) + static_cast<long>(list.size())) %
                                          static_cast<long>(list.size());
                                    loadPath(list[static_cast<size_t>(idx)].string());
                                }
                                break;
                            }
                            case svui::Hit::SettingsClose:
                                if (st.settingsOpen) {
                                    st.settingsOpen = false;
                                    st.helpOpen = false;
                                    st.aboutOpen = false;
                                    overlay.SetDirty();
                                }
                                break;
                            case svui::Hit::FirstRunSetDefault: {
                                std::string err;
                                const int n = svmime::SetAsDefaultViewer(&err);
                                if (n > 0) {
                                    Trace("default viewer associations set");
                                } else if (!err.empty()) {
                                    std::fprintf(stderr, "starview: %s\n", err.c_str());
                                    svmime::MarkAssociationsApplied();
                                } else {
                                    svmime::MarkAssociationsApplied();
                                }
                                st.firstRun = false;
                                st.defaultViewerResult = n > 0 ? "Starview is now the default image viewer"
                                                               : "Could not register as default viewer";
                                overlay.SetDirty();
                                break;
                            }
                            case svui::Hit::FirstRunSkip:
                                svmime::MarkAssociationsApplied();
                                st.firstRun = false;
                                overlay.SetDirty();
                                break;
                            case svui::Hit::RowSetDefaultViewer: {
                                std::string err;
                                // selftest drives real clicks; never let it rewrite
                                // the user's real mimeapps.list.
                                const int n = g_selftestNoPersist
                                                  ? 1
                                                  : svmime::SetAsDefaultViewer(&err);
                                st.defaultViewerResult =
                                    n > 0 ? "Starview is now the default image viewer"
                                          : (err.empty() ? "Could not register as default viewer" : err);
                                overlay.SetDirty();
                                break;
                            }
                            case svui::Hit::SettingsHelp:
                                st.helpOpen = true;
                                overlay.SetDirty();
                                break;
                            case svui::Hit::HelpClose:
                                st.helpOpen = false;
                                overlay.SetDirty();
                                break;
                            case svui::Hit::SettingsBackdrop:
                                if (st.firstRun) {
                                    svmime::MarkAssociationsApplied();
                                    st.firstRun = false;
                                    overlay.SetDirty();
                                    break;
                                }
                                st.settingsOpen = false;
                                st.helpOpen = false;
                                st.aboutOpen = false;
                                overlay.SetDirty();
                                break;
                            case svui::Hit::SettingsTabVisual:
                                st.tab = 0; overlay.SetDirty(); break;
                            case svui::Hit::SettingsTabBehaviour:
                                st.tab = 1; overlay.SetDirty(); break;
                            case svui::Hit::RowTheme:
                                st.lightTheme = !st.lightTheme;
                                SaveUiSettings(st); overlay.SetDirty(); break;
                            case svui::Hit::RowInfoBar:
                                st.showInfoBar = !st.showInfoBar;
                                SaveUiSettings(st); overlay.SetDirty(); break;
                            case svui::Hit::RowZoomBelow100:
                                st.allowZoomBelow100 = !st.allowZoomBelow100;
                                SaveUiSettings(st);
                                overlay.SetDirty();
                                break;
                            case svui::Hit::RowAllowMultiInstance:
                                st.allowMultipleInstances = !st.allowMultipleInstances;
                                SaveUiSettings(st);
                                overlay.SetDirty();
                                break;
                            case svui::Hit::RowFontDec:
                                st.infoBarFontPt = std::max(10, st.infoBarFontPt - 1);
                                SaveUiSettings(st); overlay.SetDirty(); break;
                            case svui::Hit::RowFontInc:
                                st.infoBarFontPt = std::min(24, st.infoBarFontPt + 1);
                                SaveUiSettings(st); overlay.SetDirty(); break;
                            case svui::Hit::RowGpuPrev:
                                applyGpuIndex(st.gpuIndex - 1); break;
                            case svui::Hit::RowGpuNext:
                                applyGpuIndex(st.gpuIndex + 1); break;
                            case svui::Hit::RowInfoCornerPrev:
                            case svui::Hit::RowInfoCornerNext: {
                                const int n = svui::Overlay::kInfoBarPositions;
                                const int c = st.infoBarCorner;
                                st.infoBarCorner = (hit == svui::Hit::RowInfoCornerNext)
                                                       ? (c + 1) % n
                                                       : (c + n - 1) % n;
                                SaveUiSettings(st); overlay.SetDirty(); break;
                            }
                            case svui::Hit::RowResizeOnBrowse:
                                st.resizeWindowOnBrowse = !st.resizeWindowOnBrowse;
                                SaveUiSettings(st); overlay.SetDirty(); break;
                            case svui::Hit::RowMaximizeFullscreen:
                                st.maximizeIsFullscreen = !st.maximizeIsFullscreen;
                                SaveUiSettings(st); overlay.SetDirty(); break;
                            case svui::Hit::RowAlwaysOnTop:
                                st.alwaysOnTop = !st.alwaysOnTop;
                                SDL_SetWindowAlwaysOnTop(window, st.alwaysOnTop);
                                SaveUiSettings(st); overlay.SetDirty(); break;
                            case svui::Hit::RowPrefetchNeighbors:
                                st.prefetchNeighbors = !st.prefetchNeighbors;
                                if (!st.prefetchNeighbors) {
                                    // Drop cached frames and pause the worker.
                                    prefetch.SetNeighbors({}, 0, 0);
                                } else {
                                    prefetch.SetNeighbors(siblings, siblingIdx);
                                }
                                SaveUiSettings(st); overlay.SetDirty(); break;
                            case svui::Hit::RowAbout:
                                st.aboutOpen = true;
                                overlay.SetDirty(); break;
                            case svui::Hit::AboutOk:
                                st.aboutOpen = false;
                                overlay.SetDirty(); break;
                            case svui::Hit::PlayPause:
                                if (animator) {
                                    animPlaying = !animPlaying;
                                    if (animPlaying) animNextTick = SDL_GetTicks() + animDelayMs;
                                    overlay.SetDirty();
                                }
                                break;
                            case svui::Hit::PrevFrame:
                                animPlaying = false;
                                animStep(-1);
                                break;
                            case svui::Hit::NextFrame:
                                animPlaying = false;
                                animStep(+1);
                                break;
                            case svui::Hit::SeekBar: {
                                float sx = 0, sy = 0, sw = 0, shh = 0;
                                if (overlay.RectOf(svui::Hit::SeekBar, &sx, &sy, &sw, &shh) && sw > 0) {
                                    animSeek((mx - sx) / sw);
                                }
                                break;
                            }
                            case svui::Hit::RenameField:
                                // click inside the field: place the caret
                                break;
                            case svui::Hit::RenameOk:
                                renameCommit();
                                break;
                            case svui::Hit::RenameCancel:
                                renaming = false;
                                renameHint.clear();
                                overlay.SetDirty();
                                break;
                            case svui::Hit::MenuOpen:
                                menuOpen = false;
                                overlay.SetDirty();
                                openFileDialog();
                                break;
                            case svui::Hit::MenuCopyPath: {
                                SDL_SetClipboardText(WideToUtf8(currentPath).c_str());
                                menuOpen = false;
                                overlay.SetDirty();
                                break;
                            }
                            case svui::Hit::MenuReveal:
                                svfileops::RevealInFileManager(currentPath);
                                menuOpen = false;
                                overlay.SetDirty();
                                break;
                            case svui::Hit::MenuExif:
                                menuOpen = false;
                                if (st.exifOpen) {
                                    st.exifOpen = false;
                                    overlay.SetDirty();
                                } else {
                                    openExifDialog();
                                }
                                break;
                            case svui::Hit::MenuRename:
                                menuOpen = false;
                                renameBegin();
                                break;
                            case svui::Hit::MenuDelete:
                                menuOpen = false;
                                overlay.SetDirty();
                                trashCurrent();
                                break;
                            case svui::Hit::MenuSettings:
                                menuOpen = false;
                                st.settingsOpen = true;
                                st.helpOpen = false;
                                st.aboutOpen = false;
                                st.tab = 0;
                                overlay.SetDirty();
                                break;
                            case svui::Hit::MenuExit:
                                running = false;
                                break;
                            default:
                                if (menuOpen) { menuOpen = false; overlay.SetDirty(); break; }
                                // Blank state: a left click on the window opens the
                                // file picker instead of starting a pan drag.
                                if (currentPath.empty() && !st.settingsOpen && !st.firstRun && !renaming) {
                                    if (ev.button.clicks == 1) openFileDialog();
                                    break;
                                }
                                if (!st.settingsOpen && !st.firstRun && !renaming) {
                                    dragging = true;
                                    dragMoved = false;
                                    dragStartX = dragLastX = mx;
                                    dragStartY = dragLastY = my;
                                }
                                break;
                        }
                    } else if (ev.button.button == SDL_BUTTON_RIGHT) {
                        if (!st.settingsOpen && !st.firstRun && !renaming) {
                            menuOpen = true;
                            menuX = mx;
                            menuY = my;
                            overlay.SetDirty();
                        }
                    } else if (ev.button.button == SDL_BUTTON_MIDDLE) {
                        dragging = true;
                        dragMoved = false;
                        dragStartX = dragLastX = mx;
                        dragStartY = dragLastY = my;
                    }
                    break;
                }
                case SDL_EVENT_MOUSE_BUTTON_UP:
                    dragging = false;
                    break;
                case SDL_EVENT_MOUSE_WHEEL: {
                    // Ctrl+wheel is handled by the compositor; plain wheel zooms.
                    if (st.settingsOpen || st.firstRun) break;
                    if (ev.wheel.y == 0.0f) break;
                    float mx = 0, my = 0;
                    SDL_GetMouseState(&mx, &my);
                    zoomStep(ev.wheel.y > 0 ? 1 : -1, mx, my);
                    break;
                }
                case SDL_EVENT_KEY_DOWN: {
                    const SDL_Keycode key = ev.key.key;
                    const SDL_Keymod mod = static_cast<SDL_Keymod>(ev.key.mod);
                    if (renaming) {
                        // Rename box captures the keyboard.
                        if (key == SDLK_ESCAPE) {
                            renaming = false;
                            renameHint.clear();
                            overlay.SetDirty();
                        } else if (key == SDLK_RETURN || key == SDLK_KP_ENTER || key == SDLK_TAB) {
                            renameCommit();
                        } else if (key == SDLK_BACKSPACE) {
                            if (renameCursor > 0) {
                                const size_t c = static_cast<size_t>(renameCursor);
                                size_t start = c - 1;
                                while (start > 0 &&
                                       (static_cast<unsigned char>(renameText[start]) & 0xC0) == 0x80)
                                    --start;
                                renameText.erase(start, c - start);
                                renameCursor = static_cast<int>(start);
                                overlay.SetDirty();
                            }
                        } else if (key == SDLK_DELETE) {
                            const size_t c = static_cast<size_t>(renameCursor);
                            if (c < renameText.size()) {
                                size_t end = c + 1;
                                while (end < renameText.size() &&
                                       (static_cast<unsigned char>(renameText[end]) & 0xC0) == 0x80)
                                    ++end;
                                renameText.erase(c, end - c);
                                overlay.SetDirty();
                            }
                        } else if (key == SDLK_LEFT) {
                            if (renameCursor > 0) {
                                size_t start = static_cast<size_t>(renameCursor) - 1;
                                while (start > 0 &&
                                       (static_cast<unsigned char>(renameText[start]) & 0xC0) == 0x80)
                                    --start;
                                renameCursor = static_cast<int>(start);
                                overlay.SetDirty();
                            }
                        } else if (key == SDLK_RIGHT) {
                            const size_t c = static_cast<size_t>(renameCursor);
                            if (c < renameText.size()) {
                                size_t end = c + 1;
                                while (end < renameText.size() &&
                                       (static_cast<unsigned char>(renameText[end]) & 0xC0) == 0x80)
                                    ++end;
                                renameCursor = static_cast<int>(end);
                                overlay.SetDirty();
                            }
                        }
                        break;
                    }
                    if (st.firstRun) {
                        if (key == SDLK_ESCAPE) {
                            svmime::MarkAssociationsApplied();
                            st.firstRun = false;
                            overlay.SetDirty();
                        } else if (key == SDLK_RETURN || key == SDLK_SPACE) {
                            std::string err;
                            const int n = g_selftestNoPersist
                                              ? 1
                                              : svmime::SetAsDefaultViewer(&err);
                            (void)n;
                            st.firstRun = false;
                            overlay.SetDirty();
                        }
                        break;
                    }
                    if (st.settingsOpen) {
                        if (key == SDLK_ESCAPE) {
                            if (st.aboutOpen) st.aboutOpen = false;
                            else if (st.helpOpen) st.helpOpen = false;
                            else st.settingsOpen = false;
                            overlay.SetDirty();
                        } else if (st.aboutOpen && (key == SDLK_RETURN || key == SDLK_SPACE)) {
                            st.aboutOpen = false;
                            overlay.SetDirty();
                        } else if (st.helpOpen && (key == SDLK_RETURN || key == SDLK_SPACE)) {
                            st.helpOpen = false;
                            overlay.SetDirty();
                        }
                        break;
                    }
                    if (menuOpen && key == SDLK_ESCAPE) {
                        menuOpen = false;
                        overlay.SetDirty();
                        break;
                    }
                    if (key == SDLK_ESCAPE) {
                        running = false;
                    } else if (key == SDLK_Q) {
                        // Actual size (100%) — "fit to window" is E, and the
                        // zoom lock stops zooming out past fit unless enabled.
                        zoomTo(1.0f);
                    } else if (key == SDLK_F11 || key == SDLK_F) {
                        const bool fs = (SDL_GetWindowFlags(window) & SDL_WINDOW_FULLSCREEN) != 0;
                        SDL_SetWindowFullscreen(window, !fs);
                    } else if (key == SDLK_H) {
                        // A/B: plain JPEG base | Ultra HDR gain map applied
                        presenter.SetGainMapSplit(!presenter.GainMapSplit());
                        overlay.SetDirty();
                    } else if (key == SDLK_I) {
                        st.showInfoBar = !st.showInfoBar;
                        SaveUiSettings(st);
                        overlay.SetDirty();
                    } else if (key == SDLK_R) {
                        renameBegin();
                    } else if (key == SDLK_X) {
                        if (animator) {
                            animPlaying = !animPlaying;
                            if (animPlaying) animNextTick = SDL_GetTicks() + animDelayMs;
                            overlay.SetDirty();
                        }
                    } else if (key == SDLK_Z) {
                        animPlaying = false;
                        animStep(-1);
                    } else if (key == SDLK_C) {
                        animPlaying = false;
                        animStep(+1);
                    } else if (key == SDLK_DELETE) {
                        trashCurrent();
                    } else if (key == SDLK_O && (mod & SDL_KMOD_CTRL)) {
                        openFileDialog();
                    } else if (key == SDLK_COMMA && (mod & SDL_KMOD_CTRL)) {
                        st.settingsOpen = true;
                        st.tab = 0;
                        overlay.SetDirty();
                    } else if (key == SDLK_E) {
                        zoomTo(0.0f); // fit to window (an image that fits stays at 100%)
                    } else if (key == SDLK_SPACE) {
                        // Fit <-> 100% (fit == 100% for an image that fits).
                        int pw = 0, ph = 0;
                        SDL_GetWindowSizeInPixels(window, &pw, &ph);
                        const float fit = presenter.FitZoom(static_cast<uint32_t>(pw),
                                                            static_cast<uint32_t>(ph));
                        const float cur = zoom > 0.0f ? zoom : fit;
                        const bool atFit = std::fabs(cur - fit) < 0.01f;
                        zoomTo(atFit && fit < 0.99f ? 1.0f : 0.0f);
                    } else if (key == SDLK_LEFT || key == SDLK_PAGEUP ||
                               key == SDLK_RIGHT || key == SDLK_PAGEDOWN ||
                               key == SDLK_A || key == SDLK_D) {
                        // While holding the key, SDL repeats it every ~30 ms.
                        // Loading on every repeat would cancel each decode
                        // before it can finish, so skip the repeat: the
                        // latest step is applied by the coalesce timer below.
                        const bool repeat = ev.key.repeat;
                        if (!repeat) {
                            auto list = ListSiblings(fs::path(currentPath));
                            if (list.size() > 1) {
                                auto it = std::find(list.begin(), list.end(),
                                                    fs::path(currentPath));
                                long idx = it == list.end() ? 0 : (it - list.begin());
                                const bool next =
                                    (key == SDLK_RIGHT || key == SDLK_PAGEDOWN || key == SDLK_D);
                                idx = (idx + (next ? 1 : -1) +
                                       static_cast<long>(list.size())) %
                                      static_cast<long>(list.size());
                                loadPath(list[static_cast<size_t>(idx)].string());
                            }
                        } else {
                            // Record the direction; the main loop steps at
                            // whatever pace the frame decode allows.
                            navHeldDir = (key == SDLK_RIGHT || key == SDLK_PAGEDOWN ||
                                          key == SDLK_D) ? 1 : -1;
                            navHeldUntil = SDL_GetTicks() + 120;
                        }
                    } else if (key == SDLK_W || key == SDLK_UP || key == SDLK_PLUS || key == SDLK_EQUALS) {
                        float mx = 0, my = 0;
                        SDL_GetMouseState(&mx, &my);
                        zoomStep(1, mx, my);
                    } else if (key == SDLK_S || key == SDLK_DOWN || key == SDLK_MINUS) {
                        float mx = 0, my = 0;
                        SDL_GetMouseState(&mx, &my);
                        zoomStep(-1, mx, my);
                    }
                    break;
                }
                case SDL_EVENT_TEXT_INPUT:
                    if (renaming && ev.text.text) {
                        std::string txt = sanitizeRename(ev.text.text);
                        if (!txt.empty()) {
                            const size_t c = static_cast<size_t>(std::max(0, renameCursor));
                            renameText.insert(std::min(c, renameText.size()), txt);
                            renameCursor = static_cast<int>(std::min(c, renameText.size()) + txt.size());
                            renameHint.clear();
                            overlay.SetDirty();
                        }
                    }
                    break;
                case SDL_EVENT_DROP_FILE:
                    if (ev.drop.data) loadPath(ev.drop.data);
                    break;
                default:
                    break;
            }
        }

        // File dialog result (callback already ran on this thread).
        if (openDialogDone && !openDialogPath.empty()) {
            openDialogDone = 0;
            loadPath(openDialogPath);
            openDialogPath.clear();
        }

        // Deliver paths forwarded by secondary launches. Payload is
        // "<activation-token>\n<path>" (either part may be empty). Bring the
        // window to the front like tev's glfwFocusWindow: activate with the
        // token the launcher gave the secondary, else fall back to SDL.
        std::string incoming;
        while (ipc.Poll(incoming)) {
            std::string tok, path;
            const size_t nl = incoming.find('\n');
            if (nl == std::string::npos) {
                path = incoming;
            } else {
                tok = incoming.substr(0, nl);
                path = incoming.substr(nl + 1);
            }
            if (!path.empty()) loadPath(path);
            if (SDL_GetWindowFlags(window) & SDL_WINDOW_MINIMIZED)
                SDL_RestoreWindow(window);
            const bool activated = svwl::ActivateWithToken(window, tok);
            if (g_trace)
                std::fprintf(stderr, "[boot-trace] focus: activation token%s%s\n",
                             activated ? " applied" : " unavailable/failed",
                             tok.empty() ? " (none)" : "");
            if (!activated) SDL_RaiseWindow(window);
        }

        // Hit-test geometry for the borderless window (window points): the
        // control pill drags the window while it is on screen, the edges
        // resize. Keep this in sync with the overlay chrome state.
        {
            int pw = 0, ph = 0, lw = 0, lh = 0;
            SDL_GetWindowSizeInPixels(window, &pw, &ph);
            SDL_GetWindowSize(window, &lw, &lh);
            g_hitState.winW = static_cast<float>(lw);
            g_hitState.winH = static_cast<float>(lh);
            g_hitState.chromeVisible = !overlay.fullscreen || overlay.chromeRevealed;
            g_hitState.fullscreen = overlay.fullscreen;
            g_hitState.overlayModal = st.settingsOpen || st.firstRun || renaming || menuOpen;
        }
        refreshChrome();

        // --- animation timer ---
        if (animator && animPlaying && SDL_GetTicks() >= animNextTick) {
            animStep(+1);
        }

        // --- held-key navigation coalescing ---
        // While an arrow key is held, SDL repeats it every ~30 ms. Each repeat
        // just refreshes navHeldUntil; here we step once per finished frame
        // for as long as the repeats keep coming, so the held key browses at
        // whatever pace decoding allows instead of cancelling every decode
        // mid-flight. 120 ms with no repeat means the key was released.
        if (navHeldDir != 0) {
            const uint64_t now = SDL_GetTicks();
            if (now > navHeldUntil) {
                navHeldDir = 0; // key released
            } else if (frameShown) {
                const int dir = navHeldDir;
                auto list = ListSiblings(fs::path(currentPath));
                if (list.size() > 1) {
                    auto it = std::find(list.begin(), list.end(), fs::path(currentPath));
                    long idx = it == list.end() ? 0 : (it - list.begin());
                    idx = (idx + dir + static_cast<long>(list.size())) %
                          static_cast<long>(list.size());
                    loadPath(list[static_cast<size_t>(idx)].string());
                } else {
                    navHeldDir = 0;
                }
            }
        }

        tryTakeFrame();
        pumpPreview();
        pushOverlay();
        presenter.Present();
        SDL_Delay(1);
    }

    SaveUiSettings(st);
    pre.Cancel();
    presenter.Shutdown();
    SDL_DestroyWindow(window);
    SDL_Quit();
    return 0;
}
