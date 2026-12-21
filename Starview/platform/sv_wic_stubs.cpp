// ============================================================================
// sv_wic_stubs.cpp — WIC stub factory. Every method reports E_NOTIMPL.
// Native decoders cover the format matrix; WIC-only paths degrade gracefully.
// ============================================================================
#include "sv_wic.h"
#include <atomic>

namespace {

template <class Base>
struct StubBase : Base {
    HRESULT QueryInterface(REFIID riid, void** ppv) override {
        if (!ppv) return E_POINTER;
        *ppv = nullptr;
        // Only identity QI supported; cross-interface casts fail like a real
        // object that doesn't implement the requested interface.
        return E_NOINTERFACE;
    }
    ULONG AddRef() override { return ++ref_; }
    ULONG Release() override {
        ULONG r = --ref_;
        if (r == 0) delete this;
        return r;
    }
    std::atomic<ULONG> ref_{1};
};

#define STUB0(method) HRESULT method() override { return E_NOTIMPL; }

struct StubBitmapSource : StubBase<IWICBitmapSource> {
    HRESULT GetSize(UINT* w, UINT* h) override { if (w) *w = 0; if (h) *h = 0; return E_NOTIMPL; }
    HRESULT GetPixelFormat(WICPixelFormatGUID* fmt) override { if (fmt) *fmt = GUID_WICPixelFormatDontCare; return E_NOTIMPL; }
    HRESULT GetResolution(double* x, double* y) override { if (x) *x = 96.0; if (y) *y = 96.0; return E_NOTIMPL; }
    HRESULT CopyPixels(const WICRect*, UINT, UINT, BYTE*) override { return E_NOTIMPL; }
    HRESULT GetPalette(void**) override { return E_NOTIMPL; }
};

struct StubFrame : StubBase<IWICBitmapFrameDecode> {
    HRESULT GetSize(UINT* w, UINT* h) override { if (w) *w = 0; if (h) *h = 0; return E_NOTIMPL; }
    HRESULT GetPixelFormat(WICPixelFormatGUID* fmt) override { if (fmt) *fmt = GUID_WICPixelFormatDontCare; return E_NOTIMPL; }
    HRESULT GetResolution(double* x, double* y) override { if (x) *x = 96.0; if (y) *y = 96.0; return E_NOTIMPL; }
    HRESULT CopyPixels(const WICRect*, UINT, UINT, BYTE*) override { return E_NOTIMPL; }
    HRESULT GetPalette(void**) override { return E_NOTIMPL; }
    HRESULT GetMetadataQueryReader(IWICMetadataQueryReader** r) override { if (r) *r = nullptr; return E_NOTIMPL; }
    HRESULT GetColorContexts(UINT, IWICColorContext**, UINT* actual) override { if (actual) *actual = 0; return E_NOTIMPL; }
    HRESULT GetThumbnail(IWICBitmapSource** t) override { if (t) *t = nullptr; return E_NOTIMPL; }
};

struct StubDecoder : StubBase<IWICBitmapDecoder> {
    HRESULT QueryCapability(void*, DWORD* c) override { if (c) *c = 0; return E_NOTIMPL; }
    HRESULT Initialize(void*, WICDecodeOptions) override { return E_NOTIMPL; }
    HRESULT GetContainerFormat(GUID* g) override { if (g) *g = GUID{}; return E_NOTIMPL; }
    HRESULT GetDecoderInfo(void** i) override { if (i) *i = nullptr; return E_NOTIMPL; }
    HRESULT CopyPalette(void*) override { return E_NOTIMPL; }
    HRESULT GetMetadataQueryReader(void** r) override { if (r) *r = nullptr; return E_NOTIMPL; }
    HRESULT GetPreview(IWICBitmapSource** p) override { if (p) *p = nullptr; return E_NOTIMPL; }
    HRESULT GetColorContexts(UINT, void**, UINT* a) override { if (a) *a = 0; return E_NOTIMPL; }
    HRESULT GetThumbnail(IWICBitmapSource** t) override { if (t) *t = nullptr; return E_NOTIMPL; }
    HRESULT GetFrameCount(UINT* c) override { if (c) *c = 0; return E_NOTIMPL; }
    HRESULT GetFrame(UINT, IWICBitmapFrameDecode** f) override { if (f) *f = nullptr; return E_NOTIMPL; }
};

struct StubBitmap : StubBase<IWICBitmap> {
    HRESULT GetSize(UINT* w, UINT* h) override { if (w) *w = 0; if (h) *h = 0; return E_NOTIMPL; }
    HRESULT GetPixelFormat(WICPixelFormatGUID* fmt) override { if (fmt) *fmt = GUID_WICPixelFormatDontCare; return E_NOTIMPL; }
    HRESULT GetResolution(double* x, double* y) override { if (x) *x = 96.0; if (y) *y = 96.0; return E_NOTIMPL; }
    HRESULT CopyPixels(const WICRect*, UINT, UINT, BYTE*) override { return E_NOTIMPL; }
    HRESULT GetPalette(void**) override { return E_NOTIMPL; }
    HRESULT Lock(const WICRect*, DWORD, IWICBitmapLock** l) override { if (l) *l = nullptr; return E_NOTIMPL; }
    HRESULT SetPalette(void*) override { return E_NOTIMPL; }
    HRESULT SetResolution(double, double) override { return E_NOTIMPL; }
};

struct StubConverter : StubBase<IWICFormatConverter> {
    HRESULT GetSize(UINT* w, UINT* h) override { if (w) *w = 0; if (h) *h = 0; return E_NOTIMPL; }
    HRESULT GetPixelFormat(WICPixelFormatGUID* fmt) override { if (fmt) *fmt = GUID_WICPixelFormatDontCare; return E_NOTIMPL; }
    HRESULT GetResolution(double* x, double* y) override { if (x) *x = 96.0; if (y) *y = 96.0; return E_NOTIMPL; }
    HRESULT CopyPixels(const WICRect*, UINT, UINT, BYTE*) override { return E_NOTIMPL; }
    HRESULT GetPalette(void**) override { return E_NOTIMPL; }
    HRESULT Initialize(IWICBitmapSource*, REFGUID, WICBitmapDitherType, void*, double, WICBitmapPaletteType) override { return E_NOTIMPL; }
    HRESULT CanConvert(REFGUID, REFGUID, BOOL* c) override { if (c) *c = FALSE; return E_NOTIMPL; }
};

struct StubScaler : StubBase<IWICBitmapScaler> {
    HRESULT GetSize(UINT* w, UINT* h) override { if (w) *w = 0; if (h) *h = 0; return E_NOTIMPL; }
    HRESULT GetPixelFormat(WICPixelFormatGUID* fmt) override { if (fmt) *fmt = GUID_WICPixelFormatDontCare; return E_NOTIMPL; }
    HRESULT GetResolution(double* x, double* y) override { if (x) *x = 96.0; if (y) *y = 96.0; return E_NOTIMPL; }
    HRESULT CopyPixels(const WICRect*, UINT, UINT, BYTE*) override { return E_NOTIMPL; }
    HRESULT GetPalette(void**) override { return E_NOTIMPL; }
    HRESULT Initialize(IWICBitmapSource*, UINT, UINT, WICBitmapInterpolationMode) override { return E_NOTIMPL; }
};

struct StubColorContext : StubBase<IWICColorContext> {
    HRESULT InitializeFromFilename(LPCWSTR) override { return E_NOTIMPL; }
    HRESULT InitializeFromMemory(const BYTE*, UINT) override { return E_NOTIMPL; }
    HRESULT InitializeFromExifColorSpace(UINT) override { return E_NOTIMPL; }
    HRESULT GetType(WICColorContextType* t) override { if (t) *t = WICColorContextUninitialized; return E_NOTIMPL; }
    HRESULT GetProfileBytes(UINT, BYTE*, UINT* a) override { if (a) *a = 0; return E_NOTIMPL; }
    HRESULT GetExifColorSpace(UINT* v) override { if (v) *v = 0; return E_NOTIMPL; }
};

struct StubQueryReader : StubBase<IWICMetadataQueryReader> {
    HRESULT GetContainerFormat(GUID* g) override { if (g) *g = GUID{}; return E_NOTIMPL; }
    HRESULT GetLocation(UINT, WCHAR*, UINT* a) override { if (a) *a = 0; return E_NOTIMPL; }
    HRESULT GetMetadataByName(LPCWSTR, PROPVARIANT* v) override { if (v) PropVariantInit(v); return E_NOTIMPL; }
    HRESULT GetEnumerator(void** e) override { if (e) *e = nullptr; return E_NOTIMPL; }
};

struct StubWicStream : StubBase<IWICStream> {
    HRESULT Read(void*, ULONG, ULONG* r) override { if (r) *r = 0; return E_NOTIMPL; }
    HRESULT Write(const void*, ULONG, ULONG* w) override { if (w) *w = 0; return E_NOTIMPL; }
    HRESULT Seek(LONGLONG, DWORD, ULONGLONG* p) override { if (p) *p = 0; return E_NOTIMPL; }
    HRESULT Stat(void*, DWORD) override { return E_NOTIMPL; }
    HRESULT Clone(IStream** s) override { if (s) *s = nullptr; return E_NOTIMPL; }
    HRESULT InitializeFromIStream(IStream*) override { return E_NOTIMPL; }
    HRESULT InitializeFromFilename(LPCWSTR, DWORD) override { return E_NOTIMPL; }
    HRESULT InitializeFromMemory(BYTE*, DWORD) override { return E_NOTIMPL; }
    HRESULT InitializeFromIStreamRegion(IStream*, ULONGLONG, ULONGLONG) override { return E_NOTIMPL; }
};

struct StubFactory : StubBase<IWICImagingFactory> {
    HRESULT CreateDecoderFromFilename(LPCWSTR, const GUID*, DWORD, WICDecodeOptions, IWICBitmapDecoder** d) override { if (d) *d = nullptr; return E_NOTIMPL; }
    HRESULT CreateDecoderFromStream(IStream*, const GUID*, WICDecodeOptions, IWICBitmapDecoder** d) override { if (d) *d = nullptr; return E_NOTIMPL; }
    HRESULT CreateDecoderFromFileHandle(HANDLE, const GUID*, WICDecodeOptions, IWICBitmapDecoder** d) override { if (d) *d = nullptr; return E_NOTIMPL; }
    HRESULT CreateComponentInfo(REFCLSID, void** i) override { if (i) *i = nullptr; return E_NOTIMPL; }
    HRESULT CreateDecoder(REFGUID, IWICBitmapDecoder** d) override { if (d) *d = nullptr; return E_NOTIMPL; }
    HRESULT CreateEncoder(REFGUID, void** e) override { if (e) *e = nullptr; return E_NOTIMPL; }
    HRESULT CreatePalette(void** p) override { if (p) *p = nullptr; return E_NOTIMPL; }
    HRESULT CreateFormatConverter(IWICFormatConverter** c) override { if (c) *c = new StubConverter(); return S_OK; }
    HRESULT CreateBitmapScaler(IWICBitmapScaler** s) override { if (s) *s = new StubScaler(); return S_OK; }
    HRESULT CreateBitmapClipper(void** c) override { if (c) *c = nullptr; return E_NOTIMPL; }
    HRESULT CreateBitmapFlipRotator(void** r) override { if (r) *r = nullptr; return E_NOTIMPL; }
    HRESULT CreateStream(IWICStream** s) override { if (s) *s = new StubWicStream(); return S_OK; }
    HRESULT CreateColorContext(IWICColorContext** c) override { if (c) *c = new StubColorContext(); return S_OK; }
    HRESULT CreateColorTransformer(void** t) override { if (t) *t = nullptr; return E_NOTIMPL; }
    HRESULT CreateBitmap(UINT, UINT, REFGUID, WICBitmapCreateCacheOption, IWICBitmap** b) override { if (b) *b = nullptr; return E_NOTIMPL; }
    HRESULT CreateBitmapFromSource(IWICBitmapSource*, WICBitmapCreateCacheOption, IWICBitmap** b) override { if (b) *b = nullptr; return E_NOTIMPL; }
    HRESULT CreateBitmapFromSourceRect(IWICBitmapSource*, UINT, UINT, UINT, UINT, IWICBitmap** b) override { if (b) *b = nullptr; return E_NOTIMPL; }
    HRESULT CreateBitmapFromMemory(UINT, UINT, REFGUID, UINT, UINT, BYTE*, IWICBitmap** b) override { if (b) *b = nullptr; return E_NOTIMPL; }
    HRESULT CreateBitmapFromHBITMAP(HBITMAP, void*, WICBitmapAlphaChannelOption, IWICBitmap** b) override { if (b) *b = nullptr; return E_NOTIMPL; }
    HRESULT CreateBitmapFromHICON(void*, IWICBitmap** b) override { if (b) *b = nullptr; return E_NOTIMPL; }
    HRESULT CreateComponentEnumerator(DWORD, DWORD, void** e) override { if (e) *e = nullptr; return E_NOTIMPL; }
    HRESULT CreateFastMetadataEncoderFromDecoder(IWICBitmapDecoder*, void** e) override { if (e) *e = nullptr; return E_NOTIMPL; }
    HRESULT CreateFastMetadataEncoderFromFrameDecode(IWICBitmapFrameDecode*, void** e) override { if (e) *e = nullptr; return E_NOTIMPL; }
    HRESULT CreateQueryWriter(REFGUID, const GUID*, void** w) override { if (w) *w = nullptr; return E_NOTIMPL; }
    HRESULT CreateQueryWriterFromReader(IWICMetadataQueryReader*, const GUID*, void** w) override { if (w) *w = nullptr; return E_NOTIMPL; }
};

} // namespace

HRESULT SvCreateWICImagingFactory(IWICImagingFactory** out) {
    if (!out) return E_POINTER;
    *out = new StubFactory();
    return S_OK;
}