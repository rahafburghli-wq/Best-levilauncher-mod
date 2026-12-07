#include "framegen/FrameGenerationBridge.h"

#include "common.h"
#include "config.h"
#include "capture.h"
#include "hooks.h"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cctype>
#include <cstdint>
#include <initializer_list>
#include <string>
#include <thread>
#include <unistd.h>
#include <sys/system_properties.h>
#include <sys/sysinfo.h>

namespace {

std::atomic<bool> g_started{false};

struct DeviceProfile {
    std::string manufacturer;
    std::string model;
    std::string soc;
    std::string graphics;
    uint64_t ramMb = 0;
    int cpuCores = 0;
    int recommendedMultiplier = 2;
    int flowSide = 96;
    int gpuBudget = 18;
    int thermalHighC = 42;
    int thermalLowC = 39;
    std::string tier = "Conservative";
    bool lowPowerGpu = false;
    bool upstreamTestedPlatform = false;
};

std::string readProperty(const char* key) {
    char value[PROP_VALUE_MAX] = {};
    if (__system_property_get(key, value) <= 0) return {};
    return value;
}

std::string firstProperty(std::initializer_list<const char*> keys) {
    for (const char* key : keys) {
        std::string value = readProperty(key);
        if (!value.empty() && value != "unknown") return value;
    }
    return {};
}

std::string lower(std::string value) {
    std::transform(value.begin(), value.end(), value.begin(),
                   [](unsigned char ch) { return static_cast<char>(std::tolower(ch)); });
    return value;
}

bool containsAny(const std::string& value, std::initializer_list<const char*> needles) {
    const std::string text = lower(value);
    for (const char* needle : needles) {
        if (text.find(needle) != std::string::npos) return true;
    }
    return false;
}

DeviceProfile detectDeviceProfile() {
    DeviceProfile profile;
    profile.manufacturer = firstProperty({"ro.product.manufacturer", "ro.product.brand"});
    profile.model = firstProperty({"ro.product.marketname", "ro.product.model", "ro.product.device"});
    profile.soc = firstProperty({"ro.soc.model", "ro.board.platform", "ro.hardware"});
    profile.graphics = firstProperty({"ro.hardware.egl", "ro.hardware.vulkan", "ro.hardware.gpu"});
    if (profile.graphics.empty()) profile.graphics = "GPU name not exposed by Android";

    struct sysinfo info {};
    if (sysinfo(&info) == 0 && info.mem_unit > 0) {
        const uint64_t bytes = static_cast<uint64_t>(info.totalram) *
                               static_cast<uint64_t>(info.mem_unit);
        profile.ramMb = bytes / (1024ULL * 1024ULL);
    }
    const long cores = sysconf(_SC_NPROCESSORS_ONLN);
    profile.cpuCores = cores > 0 && cores < 257 ? static_cast<int>(cores) : 0;

    const std::string gpuAndSoc = profile.graphics + " " + profile.soc + " " +
                                  firstProperty({"ro.hardware", "ro.board.platform"});
    profile.lowPowerGpu = containsAny(gpuAndSoc, {"mali-g31", "mali g31", "mali-g51", "mali g51", "mali-g52", "mali g52", "mali-g57", "mali g57", "helio g99", "helio g96", "helio g88", "helio g85", "mt6789", "mediatek", "mtk"});
    // Upstream MyFG explicitly reports that it has only been tested on
    // Qualcomm Snapdragon devices. Treat anything else (including unknown
    // GPU/SoC strings) as unsupported and never install render hooks.
    profile.upstreamTestedPlatform =
        containsAny(gpuAndSoc, {"adreno", "qualcomm", "qcom", "snapdragon"}) &&
        !containsAny(gpuAndSoc, {"mali", "mediatek", "mtk", "helio"});

    // Initial profile selection is intentionally conservative. The embedded
    // GPU-time governor then raises quality only after sustained headroom and
    // reduces it quickly when interpolation competes with the game.
    if (profile.ramMb >= 12ULL * 1024ULL && profile.cpuCores >= 8) {
        profile.recommendedMultiplier = 5;
        profile.flowSide = 176;
        profile.gpuBudget = 38;
        profile.thermalHighC = 45;
        profile.thermalLowC = 42;
        profile.tier = "High performance";
    } else if (profile.ramMb >= 8ULL * 1024ULL && profile.cpuCores >= 8) {
        profile.recommendedMultiplier = 4;
        profile.flowSide = 152;
        profile.gpuBudget = 32;
        profile.thermalHighC = 44;
        profile.thermalLowC = 41;
        profile.tier = "Performance";
    } else if (profile.ramMb >= 6ULL * 1024ULL && profile.cpuCores >= 6) {
        profile.recommendedMultiplier = 3;
        profile.flowSide = 128;
        profile.gpuBudget = 26;
        profile.thermalHighC = 43;
        profile.thermalLowC = 40;
        profile.tier = "Balanced";
    } else if (profile.ramMb >= 4ULL * 1024ULL && profile.cpuCores >= 4) {
        profile.recommendedMultiplier = 2;
        profile.flowSide = 112;
        profile.gpuBudget = 20;
        profile.thermalHighC = 42;
        profile.thermalLowC = 39;
        profile.tier = "Battery-friendly";
    } else {
        profile.recommendedMultiplier = 2;
        profile.flowSide = 96;
        profile.gpuBudget = 16;
        profile.thermalHighC = 41;
        profile.thermalLowC = 38;
        profile.tier = "Low-resource";
    }

    // Mali / entry-level MediaTek parts get a lower starting ceiling. This is
    // not a hard limit: users can disable Auto Optimize to request a manual cap.
    if (profile.lowPowerGpu) {
        profile.recommendedMultiplier = std::min(profile.recommendedMultiplier, 2);
        profile.flowSide = std::min(profile.flowSide, 112);
        profile.gpuBudget = std::min(profile.gpuBudget, 22);
        profile.tier += " (Mali/MediaTek-safe)";
    }

    // Missing RAM/CPU properties must not accidentally classify the device as
    // powerful. Keep a safe fallback profile instead.
    if (profile.ramMb == 0 || profile.cpuCores == 0) {
        profile.recommendedMultiplier = 2;
        profile.flowSide = 96;
        profile.gpuBudget = 16;
        profile.thermalHighC = 41;
        profile.thermalLowC = 38;
        profile.tier = "Fallback-safe (partial hardware data)";
    }
    return profile;
}

const DeviceProfile& deviceProfile() {
    static const DeviceProfile profile = detectDeviceProfile();
    return profile;
}

void startPipelineOnce() {
    if (!deviceProfile().upstreamTestedPlatform) {
        LOGW("Frame Generation hooks blocked: device is not a detected Qualcomm/Adreno platform");
        return;
    }
    if (g_started.exchange(true))
        return;

    LOGI("Frame Generation: hooks starting; multiplier=x%d, flow=%d, adaptive=%d, budget=%d%%",
         g_cfg.multiplier, g_cfg.flow_side, g_cfg.adaptive, g_cfg.gpu_budget);

    // SurfaceControl capture is optional. The ordinary Minecraft window is
    // captured through BufferQueue / EGL / Vulkan paths below.
    if (g_cfg.hook_delay_ms <= 0 && capture::installSc())
        LOGD("SurfaceControl source hooks installed");

    std::thread([] {
        std::this_thread::sleep_for(
            std::chrono::milliseconds(50 + g_cfg.hook_delay_ms));

        // EGL / libgui / Vulkan can be loaded after Preloader's mod lifecycle.
        // Retry with a bounded schedule; failure leaves the game rendering normally.
        for (int attempt = 0; attempt < 400; ++attempt) {
            if (hooks::tryInstall()) {
                LOGI("Frame Generation capture hooks are ready");
                return;
            }
            usleep(attempt < 100 ? 100 * 1000 : 500 * 1000);
        }

        LOGW("Frame Generation could not install a supported capture path; Minecraft remains untouched");
    }).detach();
}

} // namespace

namespace myfg {

// Upstream MyFG uses this to distinguish Chromium GPU helper processes.
// UltraFramGen runs in the Minecraft app process only.
bool auxProcess() {
    return false;
}

} // namespace myfg

namespace ultraframgen::framegen {

void configure(int requestedMultiplier, bool autoOptimize) {
    const DeviceProfile& profile = deviceProfile();
    const int requested = std::clamp(requestedMultiplier, 2, 8);
    const int selected = autoOptimize
        ? std::min(requested, profile.recommendedMultiplier)
        : requested;

    // These are runtime-selected defaults, not user-facing tuning knobs.
    // Auto Optimize keeps the device-specific working resolution and GPU
    // budget; the MyFG governor observes Vulkan GPU timestamps and adjusts
    // flow resolution / generated-frame count when the game load changes.
    g_cfg.multiplier = selected;
    g_cfg.max_gen = 7;
    g_cfg.flow_side = autoOptimize ? profile.flowSide : 128;
    g_cfg.adaptive = autoOptimize ? 1 : 0;
    g_cfg.gpu_budget = autoOptimize ? profile.gpuBudget : 30;

    // Thermal protection stays enabled in both modes to avoid runaway heat.
    g_cfg.thermal = 1;
    g_cfg.thermal_hi = profile.thermalHighC;
    g_cfg.thermal_lo = profile.thermalLowC;
    g_cfg.thermal_hz = 60;

    // Let SurfaceFlinger / the actual display refresh drive presentation;
    // never assume a fixed 120 Hz panel on every Android phone.
    g_cfg.panel_hz = 0;
    g_cfg.panel_game_vote = 0;
    g_cfg.panel_anchor = 0;
    g_cfg.display_fps = 0;
    g_cfg.auto_rate = 1;
    // Do not touch the game's render path on unverified vendors. The
    // upstream capture/injection pipeline is documented as Snapdragon-tested
    // only; this project must fail closed on Mali/MediaTek and unknown GPUs.
    const int hooksAllowed = profile.upstreamTestedPlatform ? 1 : 0;
    g_cfg.hook_surface = hooksAllowed;
    g_cfg.hook_egl = hooksAllowed;
    g_cfg.hook_anw = hooksAllowed;
    g_cfg.hook_swap = hooksAllowed;
    g_cfg.hook_present = hooksAllowed;
    g_cfg.hook_vk = 0;
    g_cfg.fallback_ms = 10000;
    g_cfg.hdr = 0;
    g_cfg.hud = 0;
    g_cfg.dup_detect = 0;
    g_cfg.pts_phase = 1;
    g_cfg.pacing = 1;
    g_cfg.use_oncomplete = 1;
    g_cfg.stats = 1;
    g_cfg.sanitize();

    LOGI("Auto Optimize %s: %s %s, RAM=%llu MB, cores=%d, target=x%d (requested cap=x%d), flow=%d, budget=%d%%",
         autoOptimize ? "on" : "off",
         profile.manufacturer.c_str(), profile.model.c_str(),
         static_cast<unsigned long long>(profile.ramMb), profile.cpuCores,
         selected, requested, g_cfg.flow_side, g_cfg.gpu_budget);
}

bool isSupportedDevice() {
    return deviceProfile().upstreamTestedPlatform;
}

std::string deviceProfileSummary(int requestedMultiplier, bool autoOptimize) {
    const DeviceProfile& profile = deviceProfile();
    const int requested = std::clamp(requestedMultiplier, 2, 8);
    const int selected = autoOptimize
        ? std::min(requested, profile.recommendedMultiplier)
        : requested;

    std::string device;
    if (!profile.manufacturer.empty()) device += profile.manufacturer + " ";
    if (!profile.model.empty()) device += profile.model;
    if (device.empty()) device = "Android device";
    if (profile.ramMb > 0) device += " · " + std::to_string(profile.ramMb / 1024) + " GB RAM";
    if (profile.cpuCores > 0) device += " · " + std::to_string(profile.cpuCores) + " CPU cores";
    if (!profile.soc.empty()) device += " · SoC: " + profile.soc;
    if (!profile.graphics.empty()) device += " · Graphics: " + profile.graphics;

    std::string summary = "Detected: " + device + ". Profile: " + profile.tier + ". ";
    if (!profile.upstreamTestedPlatform) {
        summary += "Frame Generation is blocked for safety: the embedded capture pipeline is only reported as tested on Qualcomm Snapdragon/Adreno. No game-render hooks will be installed on this device. ";
    }
    if (autoOptimize) {
        summary += "Auto Optimize is ON: starts at up to " + std::to_string(selected) +
                   "x (your selected ceiling is " + std::to_string(requested) +
                   "x). GPU-time and thermal governors adjust workload while playing.";
    } else {
        summary += "Auto Optimize is OFF: manual ceiling " + std::to_string(selected) +
                   "x. Thermal protection remains active.";
    }
    return summary;
}

void setEnabled(bool enabled) {
    if (enabled && !deviceProfile().upstreamTestedPlatform) {
        g_cfg.enable = 0;
        LOGW("Frame Generation request rejected: unsupported or unverified GPU/SoC; render hooks remain disabled");
        return;
    }
    g_cfg.enable = enabled ? 1 : 0;
    if (enabled) {
        startPipelineOnce();
        LOGI("Frame Generation enabled");
    } else {
        LOGI("Frame Generation paused");
    }
}

} // namespace ultraframgen::framegen
