#pragma once

namespace levipack::framegen {

// Apply bounded settings to the embedded MyFG/WFG pipeline.
void configure(int multiplier, int flowSide, bool adaptive, int gpuBudget,
               bool thermalProtection, int thermalHighC, int thermalLowC);

// Start or pause interpolation. Hooks remain installed while the Minecraft
// process is alive so toggling the module does not patch the same functions twice.
void setEnabled(bool enabled);

} // namespace levipack::framegen
