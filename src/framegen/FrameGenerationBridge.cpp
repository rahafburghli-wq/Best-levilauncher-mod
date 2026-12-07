#include "framegen/FrameGenerationBridge.h"

#include "common.h"
#include "config.h"
#include "capture.h"
#include "hooks.h"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <thread>
#include <unistd.h>

namespace {

std::atomic<bool> g_started{false};

void startPipelineOnce() {
    if (g_started.exchange(true))
        return;

    LOGI("LeviPack Frame Generation: starting rootless Preloader adapter; multiplier=x%d, flow=%d, adaptive=%d, budget=%d%%",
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
// LeviPack runs in the Minecraft app process only.
bool auxProcess() {
    return false;
}

} // namespace myfg

namespace levipack::framegen {

void configure(int multiplier, int flowSide, bool adaptive, int gpuBudget,
               bool thermalProtection, int thermalHighC, int thermalLowC) {
    // MyFG accepts at most seven intermediate frames (eight total frames per
    // source frame). The presenter still caps output at the display refresh
    // rate and the adaptive governor may reduce the requested multiplier.
    g_cfg.multiplier = std::clamp(multiplier, 2, 8);
    g_cfg.max_gen = 7;
    g_cfg.flow_side = std::clamp(flowSide, 96, 240);
    g_cfg.adaptive = adaptive ? 1 : 0;
    g_cfg.gpu_budget = std::clamp(gpuBudget, 10, 90);
    g_cfg.thermal = thermalProtection ? 1 : 0;
    g_cfg.thermal_hi = std::clamp(thermalHighC, 38, 55);
    g_cfg.thermal_lo = std::clamp(thermalLowC, 30, g_cfg.thermal_hi - 1);
    g_cfg.thermal_hz = 60;

    // Device-specific starting profile: Redmi Note 14 4G / Mali-G57 MC2.
    // These are conservative defaults, not a claim that the Mali driver has
    // already been runtime-validated.
    g_cfg.panel_hz = 120;
    g_cfg.panel_game_vote = 1;
    g_cfg.panel_anchor = 0;
    g_cfg.display_fps = 0;
    g_cfg.auto_rate = 1;
    g_cfg.hook_surface = 1;
    g_cfg.hook_egl = 1;
    g_cfg.hook_anw = 1;
    g_cfg.hook_swap = 1;
    g_cfg.hook_present = 1;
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
}

void setEnabled(bool enabled) {
    g_cfg.enable = enabled ? 1 : 0;
    if (enabled) {
        startPipelineOnce();
        LOGI("Frame Generation enabled");
    } else {
        LOGI("Frame Generation paused");
    }
}

} // namespace levipack::framegen
