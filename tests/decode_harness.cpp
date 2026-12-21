// ============================================================================
// decode_harness.cpp — Phase 0 headless decode test (Milestones A & B)
// ----------------------------------------------------------------------------
// Usage: sv-decode-test <file> [--hdr] [--dump out.ppm]
//   Decodes via CImageLoader::LoadToFrame (the app's primary zero-copy path),
//   prints dimensions / format / loader / color metadata, optionally dumps a
//   PPM (SDR) or raw FP16 + metadata JSON (HDR).
// Exit code 0 on successful decode, 1 on failure.
// ============================================================================
#include "pch.h"
#include "ImageLoader.h"
#include "ImageTypes.h"
#include "DisplayColorInfo.h"
#include "StringUtils.h"
#include "BootPreloader.h"
#include "AnimationDecoder.h"

#include <cstdio>
#include <cstring>
#include <string>
#include <vector>
#include <chrono>
#include <csignal>
#include <csetjmp>

// SIGBUS guard: mmap'd file truncated under us (Windows SEH equivalent).
static sigjmp_buf g_busJmp;
static volatile sig_atomic_t g_busArmed = 0;
static void BusHandler(int) {
    if (g_busArmed) siglongjmp(g_busJmp, 1);
    _exit(139);
}

static const char* PixelFormatName(Starview::PixelFormat f) {
    using namespace Starview;
    switch (f) {
        case PixelFormat::BGRA8888: return "BGRA8888";
        case PixelFormat::BGRX8888: return "BGRX8888";
        case PixelFormat::RGBA8888: return "RGBA8888";
        case PixelFormat::R32G32B32A32_FLOAT: return "RGBA32F";
        case PixelFormat::R16G16B16A16_UNORM: return "RGBA16UNORM";
        case PixelFormat::R16G16B16A16_FLOAT: return "RGBA16F";
        case PixelFormat::SVG_XML: return "SVG_XML";
        case PixelFormat::SVG_WEBVIEW: return "SVG_WEBVIEW";
        default: return "?";
    }
}

static std::string W2U(std::wstring_view w) { return Starview::WideToUtf8(w); }

int main(int argc, char** argv) {
    if (argc < 2) {
        std::fprintf(stderr, "usage: %s <file> [--hdr] [--dump out.ppm]\n", argv[0]);
        return 2;
    }
    const char* path = argv[1];
    bool wantHdr = false;
    bool wantPreview = false;
    bool wantEmbed = false;
    const char* dumpPath = nullptr;
    for (int i = 2; i < argc; ++i) {
        if (!std::strcmp(argv[i], "--hdr")) wantHdr = true;
        else if (!std::strcmp(argv[i], "--preview")) wantPreview = true;
        else if (!std::strcmp(argv[i], "--embed-preview")) wantEmbed = true;
        else if (!std::strcmp(argv[i], "--dump") && i + 1 < argc) dumpPath = argv[++i];
    }

    struct sigaction sa{};
    sa.sa_handler = BusHandler;
    sigaction(SIGBUS, &sa, nullptr);

    std::wstring wpath = Starview::Utf8ToWide(path);

    if (wantEmbed) {
        // RAW embedded camera JPEG preview (shown before the full render).
        auto e0 = std::chrono::steady_clock::now();
        CImageLoader::EmbeddedPreview pv;
        const bool eok = CImageLoader::LoadRawEmbeddedPreview(wpath.c_str(), &pv);
        double ems = std::chrono::duration<double, std::milli>(
                         std::chrono::steady_clock::now() - e0).count();
        std::printf("embed-preview: %s %dx%d stride=%d %.2f ms\n",
                    eok ? "ok" : "none", pv.width, pv.height, pv.stride, ems);
        if (eok && dumpPath) {
            const std::string pp = std::string(dumpPath) + ".embed.ppm";
            if (FILE* pf = std::fopen(pp.c_str(), "wb")) {
                std::fprintf(pf, "P6\n%d %d\n255\n", pv.width, pv.height);
                for (int y = 0; y < pv.height; ++y)
                    for (int x = 0; x < pv.width; ++x) {
                        const uint8_t* q = &pv.bgra[(size_t)y * pv.stride + x * 4];
                        std::fputc(q[2], pf); std::fputc(q[1], pf); std::fputc(q[0], pf);
                    }
                std::fclose(pf);
                std::printf("    embed dumped -> %s\n", pp.c_str());
            }
        }
    }

    CImageLoader loader;
    // WIC factory stub: native decoders do the work; WIC paths report E_NOTIMPL.
    IWICImagingFactory* wic = nullptr;
    SvCreateWICImagingFactory(&wic);
    loader.Initialize(wic);

    Starview::RawImageFrame frame;
    CImageLoader::ImageMetadata meta;
    std::wstring loaderName;

    auto t0 = std::chrono::steady_clock::now();
    HRESULT hr;
    if (sigsetjmp(g_busJmp, 1) == 0) {
        g_busArmed = 1;
        // targetHdrHeadroomStops: -1 = keep native float/HDR output when
        // preserveFloat=true; 0 = force SDR collapse (Lite default).
        // --preview exercises the progressive path (row callback + sink),
        // which must produce identical final pixels to the plain path.
        Starview::LongJobPreview sink;
        hr = loader.LoadToFrame(wpath.c_str(), &frame, nullptr, 0, 0, &loaderName,
                                {}, &meta, true, false,
                                wantHdr ? -1.0f : 0.0f,
                                Starview::ColorPrimaries::SRGB, nullptr,
                                /*preserveFloat=*/wantHdr,
                                wantPreview ? &sink : nullptr);
        if (wantPreview) {
            std::printf("    preview: serial=%llu snap=%zu bytes src=%dx%d grid=%dx%d step=%d\n",
                        (unsigned long long)sink.serial, sink.snap.size(),
                        sink.srcW.load(), sink.srcH.load(),
                        sink.outW.load(), sink.outH.load(), sink.step);
            if (dumpPath) {
                std::string pp = std::string(dumpPath) + ".preview.ppm";
                if (FILE* pf = std::fopen(pp.c_str(), "wb")) {
                    const int ow = sink.outW.load(), oh = sink.outH.load();
                    std::fprintf(pf, "P6\n%d %d\n255\n", ow, oh);
                    for (int y = 0; y < oh; ++y)
                        for (int x = 0; x < ow; ++x) {
                            const uint8_t* q = &sink.snap[(size_t)(y * ow + x) * 4];
                            std::fputc(q[2], pf); std::fputc(q[1], pf); std::fputc(q[0], pf);
                        }
                    std::fclose(pf);
                    std::printf("    preview dumped -> %s\n", pp.c_str());
                }
            }
        }
        g_busArmed = 0;
    } else {
        g_busArmed = 0;
        std::fprintf(stderr, "FAIL: SIGBUS (mapped file read fault)\n");
        return 1;
    }
    auto t1 = std::chrono::steady_clock::now();
    double ms = std::chrono::duration<double, std::milli>(t1 - t0).count();

    if (FAILED(hr) || !frame.pixels) {
        std::fprintf(stderr, "FAIL: hr=0x%08X (%s)\n", (unsigned)hr, W2U(loaderName).c_str());
        if (wic) wic->Release();
        return 1;
    }

    std::printf("ok  %dx%d  fmt=%s  loader=%s  %.2f ms\n",
                frame.width, frame.height, PixelFormatName(frame.format),
                W2U(loaderName).c_str(), ms);
    std::printf("    format=%s details=%s orient=%d pages=%u/%u\n",
                W2U(meta.Format).c_str(), W2U(meta.FormatDetails).c_str(),
                frame.exifOrientation, frame.currentPage, frame.pageCount);
    std::printf("    color: space=%d transfer=%d primaries=%d depth=%u icc=%zu bytes hasIcc=%d\n",
                (int)frame.colorInfo.dataSpace, (int)frame.colorInfo.transfer,
                (int)frame.colorInfo.primaries, frame.colorInfo.nominalBitDepth,
                frame.iccProfile.size(), (int)frame.colorInfo.hasEmbeddedIcc);
    const auto& h = frame.hdrMetadata;
    std::printf("    hdr: valid=%d isHdr=%d sceneLinear=%d nits=%d gainMap=%d applied=%d\n",
                h.isValid, h.isHdr, h.isSceneLinear, h.hasNitsMetadata, h.hasGainMap, h.gainMapApplied);
    if (h.isValid) {
        std::printf("    hdr: transfer=%d primaries=%d maxCLL=%.1f maxFALL=%.1f mastering=[%.4f..%.1f] headroom=[%.2f..%.2f] applied=%.2f\n",
                    (int)h.transfer, (int)h.primaries, h.maxCLLNits, h.maxFALLNits,
                    h.masteringMinNits, h.masteringMaxNits,
                    h.gainMapBaseHeadroom, h.gainMapAlternateHeadroom, h.gainMapAppliedHeadroom);
    }
    if (frame.animator) {
        std::printf("    animated: frames=%u\n", frame.animator->GetTotalFrames());
    }
    if (frame.auxLayer && frame.auxLayer->pixels) {
        std::printf("    aux layer (gain map): %dx%d stride=%d bpp=%d\n",
                    frame.auxLayer->width, frame.auxLayer->height,
                    frame.auxLayer->stride, frame.auxLayer->bytesPerPixel);
    }

    if (dumpPath) {
        FILE* f = std::fopen(dumpPath, "wb");
        if (!f) { std::fprintf(stderr, "cannot open dump file\n"); return 1; }
        using namespace Starview;
        if (frame.format == PixelFormat::BGRA8888 || frame.format == PixelFormat::BGRX8888 ||
            frame.format == PixelFormat::RGBA8888) {
            std::fprintf(f, "P6\n%d %d\n255\n", frame.width, frame.height);
            const bool bgra = frame.format != PixelFormat::RGBA8888;
            std::vector<uint8_t> row(frame.width * 3);
            for (int y = 0; y < frame.height; ++y) {
                const uint8_t* src = frame.pixels + (size_t)y * frame.stride;
                for (int x = 0; x < frame.width; ++x) {
                    row[x*3+0] = src[x*4 + (bgra ? 2 : 0)];
                    row[x*3+1] = src[x*4 + 1];
                    row[x*3+2] = src[x*4 + (bgra ? 0 : 2)];
                }
                std::fwrite(row.data(), 1, row.size(), f);
            }
        } else if (frame.format == PixelFormat::R16G16B16A16_FLOAT) {
            // raw little-endian FP16 RGBA + sidecar info
            std::fwrite(frame.pixels, 1, (size_t)frame.stride * frame.height, f);
        } else if (frame.format == PixelFormat::R32G32B32A32_FLOAT) {
            std::fwrite(frame.pixels, 1, (size_t)frame.stride * frame.height, f);
        } else if (frame.format == PixelFormat::R16G16B16A16_UNORM) {
            std::fwrite(frame.pixels, 1, (size_t)frame.stride * frame.height, f);
        } else {
            std::fprintf(stderr, "dump: unsupported pixel format\n");
            std::fclose(f);
            return 1;
        }
        std::fclose(f);
        std::printf("    dumped -> %s\n", dumpPath);
    }

    frame.Release();
    if (wic) wic->Release();
    return 0;
}