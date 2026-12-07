#include "framegen/FrameGenerationBridge.h"

#include "common.h"
#include "config.h"
#include "capture.h"
#include "hooks.h"
#include "vk_ctx.h"
#include "vkr_dis.h"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstdlib>
#include <mutex>
#include <cctype>
#include <cstdint>
#include <initializer_list>
#include <string>
#include <thread>
#include <unistd.h>
#include <sys/system_properties.h>
#include <sys/sysinfo.h>

namespace {

std::mutex g_pipelineStartMutex;
uint64_t g_startGeneration = 0;
bool g_startInProgress = false;
bool g_captureHooksReady = false;
std::mutex g_maliProbeMutex;
int g_maliProbeState = 0; // 0=not run, 1=passed, -1=failed
std::string g_maliProbeMessage = "Mali-G57 backend has not been checked yet";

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
    bool maliG57Candidate = false;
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
    // Redmi Note 14 4G / Helio G99-Ultra / Mali-G57 gets an experimental
    // path only after a real Vulkan, WFG and AHardwareBuffer preflight.
    profile.maliG57Candidate =
        containsAny(gpuAndSoc, {"mali-g57", "mali g57", "mt6789"}) &&
        !profile.upstreamTestedPlatform;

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

// Run the optical-flow backend checks before installing hooks into Minecraft.
// This catches missing Vulkan 1.1 features, unsupported WFG storage formats,
// and broken Android Hardware Buffer import/output paths while the game is in
// its menu. No Minecraft renderer functions are patched by this probe.
bool probeMaliBackend() {
    std::lock_guard<std::mutex> lock(g_maliProbeMutex);
    if (g_maliProbeState != 0) return g_maliProbeState == 1;

    const DeviceProfile& profile = deviceProfile();
    if (!profile.maliG57Candidate) {
        g_maliProbeState = -1;
        g_maliProbeMessage = "This device is not an approved Mali-G57 experimental target";
        return false;
    }

    // Start with the original DIS compute path. The default hybrid estimator
    // was tuned on Adreno hardware and is not the first choice for Mali G57.
    setenv("WFG_ENGINE", "dis", 1);

    VkCtx vk;
    VkrDis* wfg = nullptr;
    AhbImage outputRing{};
    AhbImage inputProbe{};
    AHardwareBuffer* inputAhb = nullptr;
    std::string failure;

    if (!vk.init()) {
        failure = "Vulkan 1.1 device, AHB, or foreign-queue setup failed";
    } else if (!vkr_dis_bind_dispatch(vk.gipa, vk.inst)) {
        failure = "WFG could not resolve Vulkan entry points";
    } else if (!(wfg = vkr_dis_create(vk.dev, vk.phys))) {
        failure = "Mali driver did not pass WFG shader/format/pipeline checks";
    } else {
        vkr_dis_configure(wfg, 96, 60, 60.0f);
        const VkrDisContentRect rect{0, 0, 320, 180};
        if (!vkr_dis_prepare(wfg, 320, 180, VK_FORMAT_R8G8B8A8_UNORM, rect)) {
            failure = "WFG could not allocate its optical-flow images for RGBA8";
        } else {
            const VkImageUsageFlags ringUsage =
                VK_IMAGE_USAGE_TRANSFER_SRC_BIT |
                VK_IMAGE_USAGE_TRANSFER_DST_BIT |
                VK_IMAGE_USAGE_SAMPLED_BIT;
            if (!vk.createRingImage(320, 180, ringUsage, &outputRing)) {
                failure = "Android Hardware Buffer output-ring import failed";
            } else {
                AHardwareBuffer_Desc desc{};
                desc.width = 320;
                desc.height = 180;
                desc.layers = 1;
                desc.format = AHARDWAREBUFFER_FORMAT_R8G8B8A8_UNORM;
                desc.usage = AHARDWAREBUFFER_USAGE_GPU_COLOR_OUTPUT |
                             AHARDWAREBUFFER_USAGE_GPU_SAMPLED_IMAGE;
                if (AHardwareBuffer_allocate(&desc, &inputAhb) != 0 || !inputAhb) {
                    failure = "Android Hardware Buffer input allocation failed";
                } else if (!vk.importAhb(inputAhb, VK_IMAGE_USAGE_TRANSFER_SRC_BIT, &inputProbe)) {
                    failure = "Vulkan could not import a sampled game-frame AHardwareBuffer";
                } else {
                    vk.destroyImage(&inputProbe);
                    inputAhb = nullptr; // destroyImage released the imported buffer reference
                }
            }
        }
    }

    if (vk.dev && vk.f.DeviceWaitIdle) vk.f.DeviceWaitIdle(vk.dev);
    if (inputProbe.image || inputProbe.ahb) vk.destroyImage(&inputProbe);
    if (inputAhb) AHardwareBuffer_release(inputAhb);
    if (outputRing.image || outputRing.ahb) vk.destroyImage(&outputRing);
    if (wfg) vkr_dis_destroy(wfg);
    vk.destroy();

    if (!failure.empty()) {
        g_maliProbeState = -1;
        g_maliProbeMessage = "Mali-G57 preflight failed: " + failure + ". Frame generation remains off; Minecraft hooks were not installed.";
        LOGW("%s", g_maliProbeMessage.c_str());
        return false;
    }

    g_maliProbeState = 1;
    g_maliProbeMessage = "Mali-G57 preflight passed: Vulkan/WFG shaders, optical-flow resources, and AHardwareBuffer import/output were verified. Experimental BufferQueue-only capture will be used.";
    LOGI("%s", g_maliProbeMessage.c_str());
    return true;
}

void applyMaliSafeCaptureProfile() {
    // Avoid the private Surface::queueBuffer hook on the experimental
    // Android 16/Mali path. Read buffers through BufferQueue request/attach/
    // queue slot tracking, and find the game window through public Android
    // ANativeWindow/EGL entry points only.
    g_cfg.hook_surface = 0;
    g_cfg.hook_egl = 1;
    g_cfg.hook_anw = 2;
    g_cfg.hook_swap = 0;
    g_cfg.hook_present = 0;
    g_cfg.hook_vk = 0;
    g_cfg.hook_sc = 0;
    g_cfg.hook_bbq = 0;
    g_cfg.elect_blast = 0;
    g_cfg.queue_prio = 0;
    // The selected multiplier and workload budget are set by configure().
    // Keep this function limited to the capture hooks that are safe for Mali.
    g_cfg.hook_delay_ms = 250;
    g_cfg.hdr = 0;
}

bool startPipelineOnce() {
    const DeviceProfile& profile = deviceProfile();
    if (profile.maliG57Candidate) {
        if (!probeMaliBackend()) return false;
        applyMaliSafeCaptureProfile();
    } else if (!profile.upstreamTestedPlatform) {
        LOGW("Frame Generation hooks blocked: this device is neither a Qualcomm/Adreno device nor the Mali-G57 experimental target");
        return false;
    }

    uint64_t generation = 0;
    {
        std::lock_guard<std::mutex> lock(g_pipelineStartMutex);
        if (g_captureHooksReady || g_startInProgress)
            return true;
        g_startInProgress = true;
        generation = ++g_startGeneration;
    }

    LOGI("Frame Generation: hooks starting; multiplier=x%d, max-generated=%d, flow=%d, adaptive=%d, budget=%d%%",
         g_cfg.multiplier, g_cfg.max_gen, g_cfg.flow_side, g_cfg.adaptive, g_cfg.gpu_budget);

    const bool installSurfaceControlSource =
        !profile.maliG57Candidate && g_cfg.hook_delay_ms <= 0;

    std::thread([generation, installSurfaceControlSource] {
        std::this_thread::sleep_for(
            std::chrono::milliseconds(50 + g_cfg.hook_delay_ms));

        // A disabled module must never install hooks later in the background.
        for (int attempt = 0; attempt < 400; ++attempt) {
            bool installed = false;
            {
                // Serialize the last enabled-state check and the hook attempt
                // with setEnabled(false), closing the toggle/install race.
                std::lock_guard<std::mutex> lock(g_pipelineStartMutex);
                if (generation != g_startGeneration || !g_cfg.enable) {
                    if (generation == g_startGeneration)
                        g_startInProgress = false;
                    LOGI("Frame Generation hook installation cancelled while disabled");
                    return;
                }

                if (installSurfaceControlSource && !capture::scArmed() &&
                    capture::installSc()) {
                    LOGD("SurfaceControl source hooks installed");
                }
                installed = hooks::tryInstall();
                if (installed && generation == g_startGeneration) {
                    g_captureHooksReady = true;
                    g_startInProgress = false;
                    LOGI("Frame Generation capture hooks are ready");
                }
            }
            if (installed) return;
            usleep(attempt < 100 ? 100 * 1000 : 500 * 1000);
        }

        {
            std::lock_guard<std::mutex> lock(g_pipelineStartMutex);
            if (generation == g_startGeneration)
                g_startInProgress = false;
        }
        LOGW("Frame Generation capture hooks could not be installed; Minecraft rendering remains unmodified. Toggle Frame Generation off and on to retry.");
    }).detach();
    return true;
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
    const int runtimeMultiplier = selected;

    // max_gen is the actual per-source-frame generation cap (0..7), while
    // multiplier is the requested output factor (2x..8x). Keep them aligned:
    // an 8x request needs up to seven generated frames. Adaptive control can
    // still reduce this at runtime when the GPU or thermal budget is exceeded.
    g_cfg.multiplier = runtimeMultiplier;
    g_cfg.max_gen = runtimeMultiplier - 1;
    g_cfg.flow_side = profile.maliG57Candidate
        ? 96
        : (autoOptimize ? profile.flowSide : 128);
    g_cfg.adaptive = (profile.maliG57Candidate || autoOptimize) ? 1 : 0;
    g_cfg.gpu_budget = profile.maliG57Candidate
        ? (autoOptimize ? 12 : 18)
        : (autoOptimize ? profile.gpuBudget : 30);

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
    // Qualcomm retains the original capture modes. Mali-G57 uses the
    // stricter BufferQueue-only experimental profile after a Vulkan preflight.
    if (profile.maliG57Candidate) {
        applyMaliSafeCaptureProfile();
    } else {
        const int hooksAllowed = profile.upstreamTestedPlatform ? 1 : 0;
        g_cfg.hook_surface = hooksAllowed;
        g_cfg.hook_egl = hooksAllowed;
        g_cfg.hook_anw = hooksAllowed;
        g_cfg.hook_swap = hooksAllowed;
        g_cfg.hook_present = hooksAllowed;
        g_cfg.hook_vk = 0;
        g_cfg.hook_sc = profile.upstreamTestedPlatform ? -1 : 0;
    }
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

bool isDeviceCandidate() {
    const DeviceProfile& profile = deviceProfile();
    return profile.upstreamTestedPlatform || profile.maliG57Candidate;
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
    if (profile.maliG57Candidate) {
        std::lock_guard<std::mutex> lock(g_maliProbeMutex);
        summary += g_maliProbeMessage + " Auto Optimize conservatively starts at up to " +
                   std::to_string(selected) +
                   "x; with Auto Optimize off, your requested ceiling up to 8x is passed to the runtime governor. Mali capture remains experimental.";
    } else if (profile.upstreamTestedPlatform) {
        summary += "Qualcomm/Adreno backend detected. ";
    } else {
        summary += "Frame Generation is unavailable on this unvalidated GPU/SoC; no render hooks will be installed. ";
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

bool setEnabled(bool enabled) {
    if (!enabled) {
        {
            std::lock_guard<std::mutex> lock(g_pipelineStartMutex);
            g_cfg.enable = 0;
            if (!g_captureHooksReady) {
                ++g_startGeneration;
                g_startInProgress = false;
            }
        }
        LOGI("Frame Generation paused");
        return true;
    }

    const DeviceProfile& profile = deviceProfile();
    if (!profile.upstreamTestedPlatform && !profile.maliG57Candidate) {
        g_cfg.enable = 0;
        LOGW("Frame Generation request rejected: unsupported GPU/SoC; renderer hooks remain disabled");
        return false;
    }
    if (!startPipelineOnce()) {
        g_cfg.enable = 0;
        return false;
    }

    // Do not enable the pipeline until the Vulkan/WFG preflight has completed.
    {
        std::lock_guard<std::mutex> lock(g_pipelineStartMutex);
        g_cfg.enable = 1;
    }
    LOGI("Frame Generation enabled");
    return true;
}

} // namespace ultraframgen::framegen
