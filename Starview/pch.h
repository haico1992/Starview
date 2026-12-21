#pragma once
// [VFS-STABILITY-FIX] Build: 20260515.2
// Platform-split for the Linux port (Phase 0): Windows path unchanged;
// Linux path uses the Win32 compat layer in platform/.

#ifdef _WIN32

// Windows headers
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#include <windowsx.h>
#include <shlwapi.h>
#include <imm.h>

// Spartan Bedrock (Zero-cost types only)
#include <cstdint>
#include <cstddef>
#include <cwchar>
#include <string>
#include <string_view>
#include <vector>
#include <array>
#include <unordered_map>
#include <unordered_set>
#include <type_traits>
#include <utility>
#include <concepts>
#include <bit>
#include <memory>
#include <mutex>
#include <shared_mutex>
#include <atomic>
#include <thread>
#include <algorithm>
#include <chrono>
#include <optional>
#include <expected>
#include <span>

// [Critical] Resolve Windows macro interference BEFORE Direct2D/DirectWrite headers
#undef DrawText
#undef DrawTextW

// Direct2D and DirectWrite
#include <d2d1_3.h>
#include <d2d1effects.h>
#include <d2d1effects_1.h>
#include <d2d1effects_2.h>
#include <d3d11_4.h>
#include <dxgi1_6.h>
#include <dwrite.h>
#include <wincodec.h>

// COM smart pointers
#include <wrl/client.h>
#ifndef ComPtr
using Microsoft::WRL::ComPtr;
#endif

// Pragmas for linking
#pragma comment(lib, "d2d1.lib")
#pragma comment(lib, "d3d11.lib")
#pragma comment(lib, "dxgi.lib")
#pragma comment(lib, "dxguid.lib")
#pragma comment(lib, "dwrite.lib")
#pragma comment(lib, "windowscodecs.lib")
#pragma comment(lib, "shlwapi.lib") // [SVG] For SHCreateMemStream
#pragma comment(lib, "ole32.lib")   // [SVG] For CreateStreamOnHGlobal
#pragma comment(lib, "imm32.lib")

#else // !_WIN32 — Linux port (Phase 0)

// Win32 compatibility layer (types, HRESULT, file/mmap, sync, WIC stubs)
#include "platform/sv_compat.h"
#include "platform/sv_wic.h"
#include "platform/wrl/client.h"

#ifndef ComPtr
using Microsoft::WRL::ComPtr;
#endif

// Spartan Bedrock (same surface as the Windows path)
#include <cstdint>
#include <cstddef>
#include <cwchar>
#include <string>
#include <string_view>
#include <vector>
#include <array>
#include <unordered_map>
#include <unordered_set>
#include <type_traits>
#include <utility>
#include <concepts>
#include <bit>
#include <memory>
#include <mutex>
#include <shared_mutex>
#include <atomic>
#include <thread>
#include <algorithm>
#include <chrono>
#include <optional>
#include <expected>
#include <span>

#endif // _WIN32

// Helper macro for HRESULT checking