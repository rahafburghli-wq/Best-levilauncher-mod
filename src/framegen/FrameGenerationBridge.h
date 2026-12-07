#pragma once

#include <string>

namespace ultraframgen::framegen {

// Detect the Android device and apply a bounded profile to the embedded
// Vulkan optical-flow pipeline. In Auto Optimize mode the selected multiplier
// is a ceiling; the device profile and runtime GPU governor may lower it.
void configure(int requestedMultiplier, bool autoOptimize);

// True only when a Qualcomm/Adreno platform is positively identified.
// Unknown and Mali/MediaTek devices are rejected because upstream MyFG
// reports testing only on Snapdragon hardware.
bool isSupportedDevice();

// Human-readable device/profile summary for the LeviLauncher mod settings.
std::string deviceProfileSummary(int requestedMultiplier, bool autoOptimize);

// Start or pause interpolation. Hooks remain installed while the Minecraft
// process is alive so toggling the module does not patch the same functions twice.
void setEnabled(bool enabled);

} // namespace ultraframgen::framegen
