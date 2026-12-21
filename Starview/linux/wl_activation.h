// ============================================================================
// wl_activation.h — bring an already-running Starview window to the front
// ----------------------------------------------------------------------------
// Tev solves "second launch must focus the first window" by calling
// glfwFocusWindow(), whose Wayland backend issues an xdg_activation_v1 token
// request for its own surface. SDL3 only uses a token from the environment
// (XDG_ACTIVATION_TOKEN, set by the launcher — e.g. KIO/Dolphin pass one when
// they spawn us). So: the secondary process forwards its env token in the IPC
// payload, and the primary activates its own wl_surface with it here.
// ============================================================================
#pragma once
#include <string>

struct SDL_Window;

namespace svwl {

// Send xdg_activation_v1.activate(token, window's wl_surface) so the
// compositor raises + focuses the window. `token` comes from the launching
// app (XDG_ACTIVATION_TOKEN). Returns false when not on Wayland, no token,
// or the protocol is unavailable.
bool ActivateWithToken(SDL_Window* window, const std::string& token);

} // namespace svwl
