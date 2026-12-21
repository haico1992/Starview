// ============================================================================
// wl_activation.cpp — xdg_activation_v1 for focusing the running instance
// ----------------------------------------------------------------------------
// Tev brings its window forward with glfwFocusWindow(), whose Wayland backend
// uses xdg_activation_v1. SDL3 cannot do that for an arbitrary token, but it
// exposes the raw wl_display / wl_surface through window properties, so we
// bind xdg_activation_v1 ourselves on a private event queue and call
// xdg_activation_v1.activate(token, surface).
//
// The token is the one the launcher (KIO/Dolphin, xdg-desktop-portal, the
// shell) puts in XDG_ACTIVATION_TOKEN when it starts a second Starview
// process; that process forwards it in the single-instance IPC payload.
// ============================================================================
#include "wl_activation.h"

#include <SDL3/SDL.h>
#include <SDL3/SDL_properties.h>

#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>

#include <wayland-client.h>

#include "xdg-activation-v1-client-protocol.h"

namespace svwl {

namespace {

struct ActivationHolder {
    xdg_activation_v1* activation = nullptr;
};

void OnGlobal(void* data, wl_registry* reg, uint32_t name, const char* interface,
              uint32_t version) {
    auto* h = static_cast<ActivationHolder*>(data);
    if (std::strcmp(interface, xdg_activation_v1_interface.name) == 0 && !h->activation) {
        const uint32_t v = version < 1 ? version : 1;
        h->activation = static_cast<xdg_activation_v1*>(
            wl_registry_bind(reg, name, &xdg_activation_v1_interface, v));
    }
}

void OnGlobalRemove(void*, wl_registry*, uint32_t) {}

const wl_registry_listener kRegistryListener = {OnGlobal, OnGlobalRemove};

} // namespace

bool ActivateWithToken(SDL_Window* window, const std::string& token) {
    if (!window || token.empty()) return false;
    const char* video = SDL_GetCurrentVideoDriver();
    if (!video || std::strcmp(video, "wayland") != 0) return false;

    wl_display* display = static_cast<wl_display*>(SDL_GetPointerProperty(
        SDL_GetGlobalProperties(), SDL_PROP_GLOBAL_VIDEO_WAYLAND_WL_DISPLAY_POINTER, nullptr));
    wl_surface* surface = static_cast<wl_surface*>(SDL_GetPointerProperty(
        SDL_GetWindowProperties(window), SDL_PROP_WINDOW_WAYLAND_SURFACE_POINTER, nullptr));
    if (!display || !surface) return false;

    // Private queue so our registry roundtrip cannot steal SDL's events.
    wl_event_queue* queue = wl_display_create_queue(display);
    if (!queue) return false;

    wl_registry* registry = wl_display_get_registry(display);
    wl_proxy_set_queue(reinterpret_cast<wl_proxy*>(registry), queue);

    ActivationHolder holder;
    wl_registry_add_listener(registry, &kRegistryListener, &holder);
    wl_display_roundtrip_queue(display, queue);

    bool ok = false;
    if (holder.activation) {
        xdg_activation_v1_activate(holder.activation, token.c_str(), surface);
        wl_display_flush(display);
        // Give the compositor a chance to process it before we destroy the
        // object (destroying before the request is read would drop it).
        wl_display_roundtrip_queue(display, queue);
        xdg_activation_v1_destroy(holder.activation);
        ok = true;
    }
    wl_registry_destroy(registry);
    wl_event_queue_destroy(queue);
    return ok;
}

} // namespace svwl
