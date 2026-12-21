// ============================================================================
// sv_gpu_select.h — Phase 4: GPU selection for the Vulkan device
// ----------------------------------------------------------------------------
// The Vulkan loader probes every installed ICD, and waking a discrete GPU
// (D3cold) costs hundreds of ms. We therefore pick the ICD up front from
// sysfs, defaulting to the integrated GPU that drives the display, and let
// the user override via the [Graphics] GpuPreference setting.
// ============================================================================
#pragma once
#include <string>
#include <vector>

namespace svgpu {

struct GpuInfo {
    std::string pci;      // e.g. 0000:05:00.0
    std::string vendor;   // "amd" | "intel" | "nvidia" | "unknown"
    std::string driver;   // e.g. amdgpu
    bool bootVga = false; // firmware-selected display GPU (iGPU on hybrids)
    bool integrated = false;
};

// Enumerate DRM cards from /sys/class/drm (no Vulkan init involved).
std::vector<GpuInfo> EnumerateGpus();

// Resolve the [Graphics] GpuPreference setting to an ICD path and apply it via
// VK_ICD_FILENAMES. Preference values: auto (default), integrated, discrete,
// amd, intel, nvidia. Returns the ICD path that was applied ("" = loader
// default). Never overrides an already-pinned VK_ICD_FILENAMES.
std::string ApplyGpuPreferenceFromSettings();

} // namespace svgpu
