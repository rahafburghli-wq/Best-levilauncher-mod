#pragma once

#include <string>

namespace ultraframgen::framegen {

// Detect the Android device and apply a bounded profile to the embedded
// Vulkan optical-flow pipeline. In Auto Optimize mode the selected multiplier
// is a ceiling; the device profile and runtime GPU governor may lower it.
void configure(int requestedMultiplier, bool autoOptimize);

// True for a known Qualcomm/Adreno platform or the experimental Mali-G57
// target. Unknown GPUs remain blocked.
bool isDeviceCandidate();

// Human-readable device/profile summary for the LeviLauncher mod settings.
std::string deviceProfileSummary(int requestedMultiplier, bool autoOptimize);

// Start or pause interpolation. Enabling returns false if the Vulkan/WFG/AHB
// preflight fails; no game-render hooks are installed on a failed preflight.
bool setEnabled(bool enabled);

} // namespace ultraframgen::framegen
