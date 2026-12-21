// ============================================================================
// sv_gpu_select.cpp — sysfs GPU discovery + ICD selection
// ============================================================================
#include "gpu_select.h"

#include "sv_ini.h"

#include <algorithm>
#include <cctype>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <cwctype>
#include <fstream>
#include <vector>

namespace svgpu {

namespace fs = std::filesystem;

namespace {

std::string ReadSysFile(const fs::path& p) {
    std::ifstream f(p);
    if (!f) return {};
    std::string s;
    std::getline(f, s);
    while (!s.empty() && (s.back() == '\n' || s.back() == ' ' || s.back() == '\r'))
        s.pop_back();
    return s;
}

std::string VendorFromPciId(const std::string& id) {
    // sysfs reports e.g. "0x1002"
    if (id == "0x1002") return "amd";
    if (id == "0x8086") return "intel";
    if (id == "0x10de") return "nvidia";
    return "unknown";
}

std::string Lower(std::string s) {
    std::transform(s.begin(), s.end(), s.begin(),
                   [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
    return s;
}

// Map a vendor to its Vulkan ICD JSON (first match in the standard dirs).
// ICD file names do not always contain the vendor name (AMD ships radeon_icd).
std::string FindIcdForVendor(const std::string& vendor) {
    if (vendor.empty() || vendor == "unknown") return {};
    std::vector<std::string> keys;
    if (vendor == "amd") keys = {"radeon", "amd"};
    else if (vendor == "intel") keys = {"intel"};
    else if (vendor == "nvidia") keys = {"nvidia"};
    else keys = {vendor};
    for (const char* dir : {"/usr/share/vulkan/icd.d", "/etc/vulkan/icd.d"}) {
        std::error_code ec;
        for (const auto& e : fs::directory_iterator(dir, ec)) {
            const std::string name = Lower(e.path().filename().string());
            if (name.size() < 5 || name.substr(name.size() - 5) != ".json") continue;
            for (const auto& k : keys)
                if (name.find(k) != std::string::npos) return e.path().string();
        }
    }
    return {};
}

} // namespace

std::vector<GpuInfo> EnumerateGpus() {
    std::vector<GpuInfo> gpus;
    std::error_code ec;
    for (const auto& e : fs::directory_iterator("/sys/class/drm", ec)) {
        const std::string name = e.path().filename().string();
        // Only cardN entries; connectors look like card0-DP-1.
        if (name.rfind("card", 0) != 0) continue;
        if (name.find('-') != std::string::npos) continue;
        if (name.size() <= 4) continue;
        const fs::path dev = e.path() / "device";
        if (!fs::exists(dev, ec)) continue;

        GpuInfo info;
        info.vendor = VendorFromPciId(ReadSysFile(dev / "vendor"));
        info.bootVga = ReadSysFile(dev / "boot_vga") == "1";
        std::error_code lec;
        if (fs::exists(dev / "driver", lec))
            info.driver = fs::read_symlink(dev / "driver", lec).filename().string();
        const fs::path pciLink = fs::read_symlink(dev, lec);
        info.pci = pciLink.filename().string();
        gpus.push_back(std::move(info));
    }
    // Classify integrated: the firmware-boot display GPU (the iGPU on hybrid
    // laptops). If no boot_vga flag exists, treat non-NVIDIA as integrated.
    const bool anyBoot = std::any_of(gpus.begin(), gpus.end(), [](const GpuInfo& g) { return g.bootVga; });
    for (auto& g : gpus) {
        g.integrated = anyBoot ? g.bootVga : (g.vendor != "nvidia");
    }
    return gpus;
}

std::string ApplyGpuPreferenceFromSettings() {
    if (getenv("VK_ICD_FILENAMES")) return getenv("VK_ICD_FILENAMES");

    const std::vector<GpuInfo> gpus = EnumerateGpus();
    if (gpus.empty()) return {};

    std::wstring prefW;
    svini::GetString(L"Graphics", L"GpuPreference", L"auto", prefW);
    std::wstring p = prefW;
    for (auto& c : p) c = static_cast<wchar_t>(std::towlower(c));

    std::string vendor;
    if (p == L"integrated" || p == L"igpu") {
        for (const auto& g : gpus)
            if (g.integrated) vendor = g.vendor;
    } else if (p == L"discrete" || p == L"dgpu") {
        for (const auto& g : gpus)
            if (!g.integrated) vendor = g.vendor;
    } else if (p == L"amd") {
        vendor = "amd";
    } else if (p == L"intel") {
        vendor = "intel";
    } else if (p == L"nvidia") {
        vendor = "nvidia";
    }
    if (vendor.empty()) {
        // auto: integrated first, then any non-NVIDIA, then anything.
        for (const auto& g : gpus)
            if (g.integrated) vendor = g.vendor;
        if (vendor.empty())
            for (const auto& g : gpus)
                if (g.vendor != "nvidia") vendor = g.vendor;
        if (vendor.empty()) vendor = gpus.front().vendor;
    }

    const std::string icd = FindIcdForVendor(vendor);
    if (!icd.empty()) setenv("VK_ICD_FILENAMES", icd.c_str(), 1);
    if (getenv("SV_BOOT_TRACE")) {
        std::fprintf(stderr, "[boot-trace] gpu preference -> vendor=%s icd=%s (%zu gpu%s)\n",
                     vendor.c_str(), icd.empty() ? "loader-default" : icd.c_str(),
                     gpus.size(), gpus.size() == 1 ? "" : "s");
    }
    return icd;
}

} // namespace svgpu
