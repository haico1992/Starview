#pragma once
// ============================================================================
// sv_wic.h — WIC interface declarations + stub factory for the Linux port.
// ----------------------------------------------------------------------------
// The core (ImageLoader.cpp, IcoDecoder.h, BootPreloader, ImageEngine) uses
// WIC as a *fallback* path. On Linux every factory method returns E_NOTIMPL;
// native decoders handle the format matrix. Signatures match the real WIC
// interfaces so the core compiles unmodified.
// ============================================================================
#ifndef SV_WIC_H
#define SV_WIC_H

#include "sv_compat.h"

// ---------------------------------------------------------------------------
// WIC enums / constants
// ---------------------------------------------------------------------------
enum WICDecodeOptions { WICDecodeMetadataCacheOnDemand = 0, WICDecodeMetadataCacheOnLoad = 1 };
enum WICBitmapCreateCacheOption { WICBitmapNoCache = 0, WICBitmapCacheOnDemand = 1, WICBitmapCacheOnLoad = 2 };
enum WICBitmapLockFlags { WICBitmapLockRead = 1, WICBitmapLockWrite = 2 };
enum WICBitmapDitherType { WICBitmapDitherTypeNone = 0 };
enum WICBitmapPaletteType { WICBitmapPaletteTypeCustom = 0, WICBitmapPaletteTypeMedianCut = 1 };
enum WICBitmapInterpolationMode { WICBitmapInterpolationModeNearestNeighbor = 0, WICBitmapInterpolationModeLinear = 1, WICBitmapInterpolationModeCubic = 2, WICBitmapInterpolationModeFant = 3 };
enum WICBitmapTransformOptions { WICBitmapTransformRotate0 = 0, WICBitmapTransformRotate90 = 1, WICBitmapTransformRotate180 = 2, WICBitmapTransformRotate270 = 3, WICBitmapTransformFlipHorizontal = 8, WICBitmapTransformFlipVertical = 16 };
enum WICColorContextType { WICColorContextUninitialized = 0, WICColorContextProfile = 1, WICColorContextExifColorSpace = 2 };
enum WICBitmapAlphaChannelOption { WICBitmapUseAlpha = 0, WICBitmapUsePremultipliedAlpha = 1, WICBitmapIgnoreAlpha = 2 };

typedef GUID WICPixelFormatGUID;

struct WICRect { INT X, Y, Width, Height; };

// Pixel format GUIDs (values match Windows so IsEqualGUID comparisons work).
#define SV_WIC_GUID(name, d1, d2, d3, b0,b1,b2,b3,b4,b5,b6,b7) \
    inline constexpr GUID name = { d1, d2, d3, { b0,b1,b2,b3,b4,b5,b6,b7 } }

SV_WIC_GUID(GUID_WICPixelFormatDontCare,            0x6fddc324,0x4e03,0x4bfe,0xb1,0x85,0x3d,0x77,0x76,0x8d,0xc9,0x00);
SV_WIC_GUID(GUID_WICPixelFormat1bppIndexed,         0x6fddc324,0x4e03,0x4bfe,0xb1,0x85,0x3d,0x77,0x76,0x8d,0xc9,0x01);
SV_WIC_GUID(GUID_WICPixelFormat2bppIndexed,         0x6fddc324,0x4e03,0x4bfe,0xb1,0x85,0x3d,0x77,0x76,0x8d,0xc9,0x02);
SV_WIC_GUID(GUID_WICPixelFormat4bppIndexed,         0x6fddc324,0x4e03,0x4bfe,0xb1,0x85,0x3d,0x77,0x76,0x8d,0xc9,0x03);
SV_WIC_GUID(GUID_WICPixelFormat8bppIndexed,         0x6fddc324,0x4e03,0x4bfe,0xb1,0x85,0x3d,0x77,0x76,0x8d,0xc9,0x04);
SV_WIC_GUID(GUID_WICPixelFormatBlackWhite,          0x6fddc324,0x4e03,0x4bfe,0xb1,0x85,0x3d,0x77,0x76,0x8d,0xc9,0x05);
SV_WIC_GUID(GUID_WICPixelFormat2bppGray,            0x6fddc324,0x4e03,0x4bfe,0xb1,0x85,0x3d,0x77,0x76,0x8d,0xc9,0x06);
SV_WIC_GUID(GUID_WICPixelFormat4bppGray,            0x6fddc324,0x4e03,0x4bfe,0xb1,0x85,0x3d,0x77,0x76,0x8d,0xc9,0x07);
SV_WIC_GUID(GUID_WICPixelFormat8bppGray,            0x6fddc324,0x4e03,0x4bfe,0xb1,0x85,0x3d,0x77,0x76,0x8d,0xc9,0x08);
SV_WIC_GUID(GUID_WICPixelFormat16bppBGR555,         0x6fddc324,0x4e03,0x4bfe,0xb1,0x85,0x3d,0x77,0x76,0x8d,0xc9,0x09);
SV_WIC_GUID(GUID_WICPixelFormat16bppBGR565,         0x6fddc324,0x4e03,0x4bfe,0xb1,0x85,0x3d,0x77,0x76,0x8d,0xc9,0x0a);
SV_WIC_GUID(GUID_WICPixelFormat16bppGray,           0x6fddc324,0x4e03,0x4bfe,0xb1,0x85,0x3d,0x77,0x76,0x8d,0xc9,0x0b);
SV_WIC_GUID(GUID_WICPixelFormat24bppBGR,            0x6fddc324,0x4e03,0x4bfe,0xb1,0x85,0x3d,0x77,0x76,0x8d,0xc9,0x0c);
SV_WIC_GUID(GUID_WICPixelFormat24bppRGB,            0x6fddc324,0x4e03,0x4bfe,0xb1,0x85,0x3d,0x77,0x76,0x8d,0xc9,0x0d);
SV_WIC_GUID(GUID_WICPixelFormat32bppBGR,            0x6fddc324,0x4e03,0x4bfe,0xb1,0x85,0x3d,0x77,0x76,0x8d,0xc9,0x0e);
SV_WIC_GUID(GUID_WICPixelFormat32bppBGRA,           0x6fddc324,0x4e03,0x4bfe,0xb1,0x85,0x3d,0x77,0x76,0x8d,0xc9,0x0f);
SV_WIC_GUID(GUID_WICPixelFormat32bppPBGRA,          0x6fddc324,0x4e03,0x4bfe,0xb1,0x85,0x3d,0x77,0x76,0x8d,0xc9,0x10);
SV_WIC_GUID(GUID_WICPixelFormat32bppGrayFloat,      0x6fddc324,0x4e03,0x4bfe,0xb1,0x85,0x3d,0x77,0x76,0x8d,0xc9,0x11);
SV_WIC_GUID(GUID_WICPixelFormat16bppGrayHalf,       0x6fddc324,0x4e03,0x4bfe,0xb1,0x85,0x3d,0x77,0x76,0x8d,0xc9,0x12);
SV_WIC_GUID(GUID_WICPixelFormat32bppRGBE,           0x6fddc324,0x4e03,0x4bfe,0xb1,0x85,0x3d,0x77,0x76,0x8d,0xc9,0x13);
SV_WIC_GUID(GUID_WICPixelFormat32bppRGBA,           0xf5c7ad2d,0x6a8d,0x43dd,0xa7,0xa8,0xa2,0x99,0x35,0x26,0x8a,0xe9);
SV_WIC_GUID(GUID_WICPixelFormat32bppRGBA1010102,    0x25236298,0x44a9,0x4a37,0x9a,0x35,0x37,0x45,0x27,0x45,0x27,0x45);
SV_WIC_GUID(GUID_WICPixelFormat32bppRGBA1010102XR,  0x005f4509,0x2961,0x4f6f,0x86,0x9d,0x39,0x39,0x39,0x39,0x39,0x39);
SV_WIC_GUID(GUID_WICPixelFormat48bppRGB,            0x6fddc324,0x4e03,0x4bfe,0xb1,0x85,0x3d,0x77,0x76,0x8d,0xc9,0x15);
SV_WIC_GUID(GUID_WICPixelFormat48bppRGBHalf,        0x6fddc324,0x4e03,0x4bfe,0xb1,0x85,0x3d,0x77,0x76,0x8d,0xc9,0x3b);
SV_WIC_GUID(GUID_WICPixelFormat64bppRGBA,           0x6fddc324,0x4e03,0x4bfe,0xb1,0x85,0x3d,0x77,0x76,0x8d,0xc9,0x16);
SV_WIC_GUID(GUID_WICPixelFormat64bppPRGBA,          0x6fddc324,0x4e03,0x4bfe,0xb1,0x85,0x3d,0x77,0x76,0x8d,0xc9,0x17);
SV_WIC_GUID(GUID_WICPixelFormat64bppRGBAHalf,       0x6fddc324,0x4e03,0x4bfe,0xb1,0x85,0x3d,0x77,0x76,0x8d,0xc9,0x3a);
SV_WIC_GUID(GUID_WICPixelFormat64bppPRGBAHalf,      0x6fddc324,0x4e03,0x4bfe,0xb1,0x85,0x3d,0x77,0x76,0x8d,0xc9,0x4d);
SV_WIC_GUID(GUID_WICPixelFormat64bppRGB,            0x6fddc324,0x4e03,0x4bfe,0xb1,0x85,0x3d,0x77,0x76,0x8d,0xc9,0x3c);
SV_WIC_GUID(GUID_WICPixelFormat64bppRGBHalf,        0x6fddc324,0x4e03,0x4bfe,0xb1,0x85,0x3d,0x77,0x76,0x8d,0xc9,0x3d);
SV_WIC_GUID(GUID_WICPixelFormat96bppRGBFloat,       0x6fddc324,0x4e03,0x4bfe,0xb1,0x85,0x3d,0x77,0x76,0x8d,0xc9,0x3e);
SV_WIC_GUID(GUID_WICPixelFormat128bppRGBAFloat,     0x6fddc324,0x4e03,0x4bfe,0xb1,0x85,0x3d,0x77,0x76,0x8d,0xc9,0x19);
SV_WIC_GUID(GUID_WICPixelFormat128bppPRGBAFloat,    0x6fddc324,0x4e03,0x4bfe,0xb1,0x85,0x3d,0x77,0x76,0x8d,0xc9,0x1a);
SV_WIC_GUID(GUID_WICPixelFormat128bppRGBFloat,      0x6fddc324,0x4e03,0x4bfe,0xb1,0x85,0x3d,0x77,0x76,0x8d,0xc9,0x1b);
SV_WIC_GUID(GUID_WICPixelFormat32bppCMYK,           0x6fddc324,0x4e03,0x4bfe,0xb1,0x85,0x3d,0x77,0x76,0x8d,0xc9,0x1c);
SV_WIC_GUID(GUID_WICPixelFormat64bppCMYK,           0x6fddc324,0x4e03,0x4bfe,0xb1,0x85,0x3d,0x77,0x76,0x8d,0xc9,0x1f);
SV_WIC_GUID(GUID_WICPixelFormat16bppGrayFixedPoint, 0x6fddc324,0x4e03,0x4bfe,0xb1,0x85,0x3d,0x77,0x76,0x8d,0xc9,0x23);
SV_WIC_GUID(GUID_WICPixelFormat32bppGrayFixedPoint, 0x6fddc324,0x4e03,0x4bfe,0xb1,0x85,0x3d,0x77,0x76,0x8d,0xc9,0x25);
SV_WIC_GUID(GUID_WICPixelFormat48bppRGBFixedPoint,  0x6fddc324,0x4e03,0x4bfe,0xb1,0x85,0x3d,0x77,0x76,0x8d,0xc9,0x26);
SV_WIC_GUID(GUID_WICPixelFormat48bppBGRFixedPoint,  0x6fddc324,0x4e03,0x4bfe,0xb1,0x85,0x3d,0x77,0x76,0x8d,0xc9,0x27);
SV_WIC_GUID(GUID_WICPixelFormat64bppRGBAFixedPoint, 0x6fddc324,0x4e03,0x4bfe,0xb1,0x85,0x3d,0x77,0x76,0x8d,0xc9,0x28);
SV_WIC_GUID(GUID_WICPixelFormat64bppBGRAFixedPoint, 0x6fddc324,0x4e03,0x4bfe,0xb1,0x85,0x3d,0x77,0x76,0x8d,0xc9,0x29);
SV_WIC_GUID(GUID_WICPixelFormat64bppRGBFixedPoint,  0x6fddc324,0x4e03,0x4bfe,0xb1,0x85,0x3d,0x77,0x76,0x8d,0xc9,0x2a);
SV_WIC_GUID(GUID_WICPixelFormat96bppRGBFixedPoint,  0x6fddc324,0x4e03,0x4bfe,0xb1,0x85,0x3d,0x77,0x76,0x8d,0xc9,0x2b);
SV_WIC_GUID(GUID_WICPixelFormat128bppRGBAFixedPoint,0x6fddc324,0x4e03,0x4bfe,0xb1,0x85,0x3d,0x77,0x76,0x8d,0xc9,0x2c);
SV_WIC_GUID(GUID_WICPixelFormat128bppRGBFixedPoint, 0x6fddc324,0x4e03,0x4bfe,0xb1,0x85,0x3d,0x77,0x76,0x8d,0xc9,0x2d);

inline constexpr GUID CLSID_WICImagingFactory = { 0xcacaf262,0x9370,0x4615,0xa1,0x3b,0x9f,0x55,0x39,0xda,0x4c,0x0a };
inline constexpr GUID CLSID_WICImagingFactory2 = { 0x317d06e8,0x5f24,0x433d,0xbd,0xf7,0x79,0xce,0x68,0xd8,0xab,0xc2 };

// ---------------------------------------------------------------------------
// Interfaces (stub implementations live in sv_wic_stubs.cpp)
// ---------------------------------------------------------------------------
struct IWICBitmapSource : IUnknown {
    static const IID& iid() { static const GUID g = {0x00000120,0xa8f2,0x4877,0xba,0x0a,0xfd,0x2b,0x66,0x45,0xfb,0x94}; return g; }
    virtual HRESULT GetSize(UINT* w, UINT* h) = 0;
    virtual HRESULT GetPixelFormat(WICPixelFormatGUID* fmt) = 0;
    virtual HRESULT GetResolution(double* dpiX, double* dpiY) = 0;
    virtual HRESULT CopyPixels(const WICRect* rc, UINT stride, UINT bufSize, BYTE* buf) = 0;
    virtual HRESULT GetPalette(void** palette) = 0;
};

struct IWICMetadataQueryReader;
struct IWICColorContext;

struct IWICBitmapFrameDecode : IWICBitmapSource {
    virtual HRESULT GetMetadataQueryReader(IWICMetadataQueryReader** reader) = 0;
    virtual HRESULT GetColorContexts(UINT count, IWICColorContext** contexts, UINT* actual) = 0;
    virtual HRESULT GetThumbnail(IWICBitmapSource** thumb) = 0;
};

struct IWICBitmapDecoder : IUnknown {
    virtual HRESULT QueryCapability(void* stream, DWORD* caps) = 0;
    virtual HRESULT Initialize(void* stream, WICDecodeOptions opts) = 0;
    virtual HRESULT GetContainerFormat(GUID* fmt) = 0;
    virtual HRESULT GetDecoderInfo(void** info) = 0;
    virtual HRESULT CopyPalette(void* palette) = 0;
    virtual HRESULT GetMetadataQueryReader(void** reader) = 0;
    virtual HRESULT GetPreview(IWICBitmapSource** preview) = 0;
    virtual HRESULT GetColorContexts(UINT count, void** contexts, UINT* actual) = 0;
    virtual HRESULT GetThumbnail(IWICBitmapSource** thumb) = 0;
    virtual HRESULT GetFrameCount(UINT* count) = 0;
    virtual HRESULT GetFrame(UINT index, IWICBitmapFrameDecode** frame) = 0;
};

struct IWICBitmapLock : IUnknown {
    virtual HRESULT GetSize(UINT* w, UINT* h) = 0;
    virtual HRESULT GetStride(UINT* stride) = 0;
    virtual HRESULT GetDataPointer(UINT* bufSize, BYTE** data) = 0;
    virtual HRESULT GetPixelFormat(WICPixelFormatGUID* fmt) = 0;
};

struct IWICBitmap : IWICBitmapSource {
    static const IID& iid() { static const GUID g = {0x00000121,0xa8f2,0x4877,0xba,0x0a,0xfd,0x2b,0x66,0x45,0xfb,0x94}; return g; }
    virtual HRESULT Lock(const WICRect* rc, DWORD flags, IWICBitmapLock** lock) = 0;
    virtual HRESULT SetPalette(void* palette) = 0;
    virtual HRESULT SetResolution(double dpiX, double dpiY) = 0;
};

struct IWICFormatConverter : IWICBitmapSource {
    virtual HRESULT Initialize(IWICBitmapSource* src, REFGUID dstFormat,
                               WICBitmapDitherType dither, void* palette,
                               double alphaThreshold, WICBitmapPaletteType paletteType) = 0;
    virtual HRESULT CanConvert(REFGUID src, REFGUID dst, BOOL* can) = 0;
};

struct IWICBitmapScaler : IWICBitmapSource {
    virtual HRESULT Initialize(IWICBitmapSource* src, UINT w, UINT h,
                               WICBitmapInterpolationMode mode) = 0;
};

struct IWICBitmapSourceTransform : IUnknown {
    virtual HRESULT CopyPixels(const WICRect* rc, UINT w, UINT h, const WICPixelFormatGUID* fmt,
                               WICBitmapTransformOptions transform,
                               UINT stride, UINT bufSize, BYTE* buf) = 0;
    virtual HRESULT GetClosestSize(UINT* w, UINT* h) = 0;
    virtual HRESULT GetClosestPixelFormat(WICPixelFormatGUID* fmt) = 0;
    virtual HRESULT DoesSupportTransform(WICBitmapTransformOptions transform, BOOL* support) = 0;
};

struct IWICColorContext : IUnknown {
    virtual HRESULT InitializeFromFilename(LPCWSTR path) = 0;
    virtual HRESULT InitializeFromMemory(const BYTE* buf, UINT size) = 0;
    virtual HRESULT InitializeFromExifColorSpace(UINT value) = 0;
    virtual HRESULT GetType(WICColorContextType* type) = 0;
    virtual HRESULT GetProfileBytes(UINT bufSize, BYTE* buf, UINT* actual) = 0;
    virtual HRESULT GetExifColorSpace(UINT* value) = 0;
};

struct IWICMetadataQueryReader : IUnknown {
    virtual HRESULT GetContainerFormat(GUID* fmt) = 0;
    virtual HRESULT GetLocation(UINT bufChars, WCHAR* buf, UINT* actual) = 0;
    virtual HRESULT GetMetadataByName(LPCWSTR name, PROPVARIANT* value) = 0;
    virtual HRESULT GetEnumerator(void** enumerator) = 0;
};

struct IWICStream : IStream {
    virtual HRESULT InitializeFromIStream(IStream* stream) = 0;
    virtual HRESULT InitializeFromFilename(LPCWSTR path, DWORD access) = 0;
    virtual HRESULT InitializeFromMemory(BYTE* buf, DWORD size) = 0;
    virtual HRESULT InitializeFromIStreamRegion(IStream* stream, ULONGLONG offset, ULONGLONG maxSize) = 0;
};

struct IWICImagingFactory : IUnknown {
    static const IID& iid() { static const GUID g = {0xec5ec8a9,0xc395,0x4314,0x9c,0x77,0x54,0xd7,0xa9,0x35,0xff,0x70}; return g; }
    virtual HRESULT CreateDecoderFromFilename(LPCWSTR path, const GUID* vendor,
                                              DWORD access, WICDecodeOptions opts,
                                              IWICBitmapDecoder** decoder) = 0;
    virtual HRESULT CreateDecoderFromStream(IStream* stream, const GUID* vendor,
                                            WICDecodeOptions opts, IWICBitmapDecoder** decoder) = 0;
    virtual HRESULT CreateDecoderFromFileHandle(HANDLE h, const GUID* vendor,
                                                WICDecodeOptions opts, IWICBitmapDecoder** decoder) = 0;
    virtual HRESULT CreateComponentInfo(REFCLSID clsid, void** info) = 0;
    virtual HRESULT CreateDecoder(REFGUID containerFormat, IWICBitmapDecoder** decoder) = 0;
    virtual HRESULT CreateEncoder(REFGUID containerFormat, void** encoder) = 0;
    virtual HRESULT CreatePalette(void** palette) = 0;
    virtual HRESULT CreateFormatConverter(IWICFormatConverter** converter) = 0;
    virtual HRESULT CreateBitmapScaler(IWICBitmapScaler** scaler) = 0;
    virtual HRESULT CreateBitmapClipper(void** clipper) = 0;
    virtual HRESULT CreateBitmapFlipRotator(void** rotator) = 0;
    virtual HRESULT CreateStream(IWICStream** stream) = 0;
    virtual HRESULT CreateColorContext(IWICColorContext** context) = 0;
    virtual HRESULT CreateColorTransformer(void** transformer) = 0;
    virtual HRESULT CreateBitmap(UINT w, UINT h, REFGUID fmt,
                                 WICBitmapCreateCacheOption opts, IWICBitmap** bitmap) = 0;
    virtual HRESULT CreateBitmapFromSource(IWICBitmapSource* src,
                                           WICBitmapCreateCacheOption opts, IWICBitmap** bitmap) = 0;
    virtual HRESULT CreateBitmapFromSourceRect(IWICBitmapSource* src, UINT x, UINT y,
                                               UINT w, UINT h, IWICBitmap** bitmap) = 0;
    virtual HRESULT CreateBitmapFromMemory(UINT w, UINT h, REFGUID fmt, UINT stride,
                                           UINT size, BYTE* data, IWICBitmap** bitmap) = 0;
    virtual HRESULT CreateBitmapFromHBITMAP(HBITMAP hbm, void* hpal,
                                            WICBitmapAlphaChannelOption opts, IWICBitmap** bitmap) = 0;
    virtual HRESULT CreateBitmapFromHICON(void* hicon, IWICBitmap** bitmap) = 0;
    virtual HRESULT CreateComponentEnumerator(DWORD types, DWORD opts, void** enumerator) = 0;
    virtual HRESULT CreateFastMetadataEncoderFromDecoder(IWICBitmapDecoder* decoder, void** encoder) = 0;
    virtual HRESULT CreateFastMetadataEncoderFromFrameDecode(IWICBitmapFrameDecode* frame, void** encoder) = 0;
    virtual HRESULT CreateQueryWriter(REFGUID metadataFormat, const GUID* vendor, void** writer) = 0;
    virtual HRESULT CreateQueryWriterFromReader(IWICMetadataQueryReader* reader, const GUID* vendor, void** writer) = 0;
};

// Factory creation (stub): returns a functional object whose methods all
// report E_NOTIMPL, so `if (factory)` guards behave like "WIC unavailable".
HRESULT SvCreateWICImagingFactory(IWICImagingFactory** out);

// iid_of<> trait specializations for IID_PPV_ARGS
template <> inline const IID& iid_of<IWICBitmapSource>() { return IWICBitmapSource::iid(); }
template <> inline const IID& iid_of<IWICBitmap>() { return IWICBitmap::iid(); }
template <> inline const IID& iid_of<IWICImagingFactory>() { return IWICImagingFactory::iid(); }
template <> inline const IID& iid_of<IWICBitmapSourceTransform>() {
    static const GUID g = {0x00000124,0xa8f2,0x4877,0xba,0x0a,0xfd,0x2b,0x66,0x45,0xfb,0x94}; return g;
}
template <> inline const IID& iid_of<IUnknown>() { static const GUID g = {0x00000000,0x0000,0x0000,0xc0,0x00,0x00,0x00,0x00,0x00,0x00,0x46}; return g; }

// IShellItemImageFactory (shell thumbnail path — always unavailable)
enum SIIGBF { SIIGBF_RESIZETOFIT = 0, SIIGBF_BIGGERSIZEOK = 1, SIIGBF_MEMORYONLY = 2, SIIGBF_ICONONLY = 4, SIIGBF_THUMBNAILONLY = 8, SIIGBF_INCACHEONLY = 16 };
struct IShellItemImageFactory : IUnknown {
    virtual HRESULT GetImage(SIZE size, DWORD flags, HBITMAP* out) = 0;
};
inline constexpr GUID IID_IShellItemImageFactory = { 0xbcc18b79,0xba16,0x442f,0x80,0xc4,0x8a,0x59,0xc3,0x0c,0x46,0x3b };
template <> inline const IID& iid_of<IShellItemImageFactory>() { return IID_IShellItemImageFactory; }

#endif // SV_WIC_H