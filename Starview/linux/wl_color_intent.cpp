// wl_color_intent.cpp — switch the WP color-management rendering intent of
// our HDR surface from perceptual to relative colorimetric.
//
// Why: SDL/Mesa create the wp_color_management_surface_v1 image description with
// rendering intent PERCEPTUAL (0). KWin 6.8's ColorPipeline::create only runs
// its Reinhard tone-mapper for Perceptual intent:
//     if (maxWhiteLuminance > maxOutputLuminance * eta && intent == Perceptual)
//         addTonemapper(...)   // f(x) = x*(1+x*v)/(1+x), f(x) <= x
// With no max_cll/mastering metadata, a PQ surface is assumed to reach
// 10000 nits, so KWin tone-maps our whole signal down (SDR white lands at
// ~54%, highlights far below the panel peak). With intent = relative (1) KWin
// skips the tone-mapper and instead clamps at the display peak, keeping SDR
// white exact and letting extended-range values reach the panel's headroom —
// which is what tev does (it sends intent 1 too).
//
// Two entry points are interposed:
//   * wl_proxy_marshal_flags — Mesa calls the Wayland client library through
//     the normal PLT, so our exported symbol wins the lookup;
//   * dlsym — the NVIDIA Vulkan driver dlopen()s libwayland-client and looks
//     the symbols up dynamically, bypassing the PLT. Handing it our
//     wl_proxy_marshal_flags keeps the rewrite working there too.
//
// SV_RELATIVE_INTENT=0 disables the rewrite (for A/B debugging).

#define _GNU_SOURCE
#include <dlfcn.h>
#include <cstdarg>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <cstdio>

struct wl_proxy;
struct wl_interface;

namespace {

using MarshalFlagsFn = struct wl_proxy* (*)(struct wl_proxy*, uint32_t,
                                           const struct wl_interface*, uint32_t,
                                           uint32_t, ...);
using GetClassFn = const char* (*)(struct wl_proxy*);
using DlsymFn = void* (*)(void*, const char*);

MarshalFlagsFn g_real = nullptr;
GetClassFn g_getClass = nullptr;
DlsymFn g_realDlsym = nullptr;
void* g_wlHandle = nullptr; // RTLD_LOCAL handle a library used for wl_* lookups

DlsymFn RealDlsym() {
    if (!g_realDlsym) {
        g_realDlsym = reinterpret_cast<DlsymFn>(dlvsym(RTLD_NEXT, "dlsym", "GLIBC_2.34"));
        if (!g_realDlsym)
            g_realDlsym = reinterpret_cast<DlsymFn>(dlvsym(RTLD_NEXT, "dlsym", "GLIBC_2.2.5"));
    }
    return g_realDlsym;
}

void* FindSymNext(const char* name) {
    DlsymFn d = RealDlsym();
    if (!d) return nullptr;
    void* s = d(RTLD_NEXT, name);
    if (!s && g_wlHandle) s = d(g_wlHandle, name);
    if (!s) {
        // SDL loads libwayland-client with RTLD_LOCAL, so RTLD_NEXT can miss
        // it. Re-open it (same already-loaded object) and look there.
        static void* lib = dlopen("libwayland-client.so.0", RTLD_NOW | RTLD_GLOBAL);
        if (lib) s = d(lib, name);
    }
    return s;
}

MarshalFlagsFn ResolveReal() {
    if (!g_real) g_real = reinterpret_cast<MarshalFlagsFn>(FindSymNext("wl_proxy_marshal_flags"));
    return g_real;
}

GetClassFn ResolveGetClass() {
    if (!g_getClass) g_getClass = reinterpret_cast<GetClassFn>(FindSymNext("wl_proxy_get_class"));
    return g_getClass;
}

bool Enabled() {
    static int en = -1;
    if (en < 0) {
        const char* v = getenv("SV_RELATIVE_INTENT");
        en = !(v && v[0] == '0');
    }
    return en != 0;
}

} // namespace

extern "C" __attribute__((visibility("default")))
struct wl_proxy* wl_proxy_marshal_flags(struct wl_proxy* proxy, uint32_t opcode,
                                       const struct wl_interface* iface,
                                       uint32_t version, uint32_t flags, ...);

// NVIDIA's driver resolves Wayland symbols with dlsym(); give it our entry.
extern "C" __attribute__((visibility("default")))
void* dlsym(void* handle, const char* symbol) {
    DlsymFn real = RealDlsym();
    // Remember a handle that resolves wl_* symbols (SDL's RTLD_LOCAL load).
    if (symbol && std::strncmp(symbol, "wl_", 3) == 0 && handle &&
        handle != RTLD_NEXT && handle != RTLD_DEFAULT && !g_wlHandle)
        g_wlHandle = handle;
    if (symbol && std::strcmp(symbol, "wl_proxy_marshal_flags") == 0 && Enabled())
        return reinterpret_cast<void*>(&wl_proxy_marshal_flags);
    if (!real) return nullptr;
    return real(handle, symbol);
}

// opcode 1 on wp_color_management_surface_v1 is set_image_description(
//   wp_image_description_v1* image_description, uint32_t render_intent)
// Protocol enum render_intent: perceptual=0, relative=1.
extern "C" __attribute__((visibility("default")))
struct wl_proxy* wl_proxy_marshal_flags(struct wl_proxy* proxy, uint32_t opcode,
                                       const struct wl_interface* iface,
                                       uint32_t version, uint32_t flags, ...) {
    MarshalFlagsFn real = ResolveReal();
    if (!real) return nullptr;

    va_list ap;
    va_start(ap, flags);
    // All Wayland request args are integer-sized (objects, ints, fds); read
    // eight ptr-sized slots so we can forward whatever the request needs.
    uintptr_t a[8] = {};
    for (int i = 0; i < 8; ++i) a[i] = va_arg(ap, uintptr_t);
    va_end(ap);

    GetClassFn getClass = ResolveGetClass();
    if (Enabled() && opcode == 1 && proxy && getClass) {
        const char* cls = getClass(proxy);
        if (cls && std::strcmp(cls, "wp_color_management_surface_v1") == 0) {
            // a[0] = image_description, a[1] = render_intent (uint32 vararg)
            if (static_cast<uint32_t>(a[1]) == 0) {
                a[1] = 1; // perceptual -> relative colorimetric
                if (getenv("SV_BOOT_TRACE"))
                    std::fprintf(stderr, "[boot-trace] wl_color: intent perceptual -> relative\n");
            }
        }
    }

    return real(proxy, opcode, iface, version, flags, a[0], a[1], a[2], a[3],
                a[4], a[5], a[6], a[7]);
}
