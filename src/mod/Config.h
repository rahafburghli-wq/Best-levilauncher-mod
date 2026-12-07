#pragma once

#include <string_view>

#include <pl/Config.hpp>

namespace ultraframgen {

struct ModConfig {
    int version = 3;
    bool frameGenerationEnabled = false;
    bool autoOptimize = true;
    int multiplier = 8;
    int flowSide = 128;
    bool adaptiveQuality = true;
    int gpuBudget = 30;
    bool thermalProtection = true;
    int thermalHighC = 43;
    int thermalLowC = 40;
};

nlohmann::json makeDefaultConfigJson();
nlohmann::json makeConfigSchemaJson();

} // namespace ultraframgen

template <> struct pl::config::Schema<ultraframgen::ModConfig> {
    static constexpr std::string_view title = "UltraFramGen Frame Generation";
    static constexpr std::string_view description =
        "Vulkan optical-flow interpolation. Eight-times is a ceiling, not a guaranteed frame rate.";

    static constexpr pl::config::FieldSchema field(std::string_view name) {
        if (name == "version")
            return {"Version", "Config schema version.", std::nullopt, std::nullopt, true};
        if (name == "frameGenerationEnabled")
            return {"Frame Generation", "Enable the optical-flow frame generation pipeline."};
        if (name == "multiplier")
            return {"Maximum Multiplier", "Requested output multiplier; limited by display refresh and GPU capacity.", 2.0, 8.0, false};
        if (name == "flowSide")
            return {"Optical Flow Resolution", "Working resolution for motion estimation. Lower values reduce GPU load.", 96.0, 240.0, false};
        if (name == "adaptiveQuality")
            return {"Adaptive Quality", "Reduce flow resolution or generated frames when GPU work exceeds its budget."};
        if (name == "gpuBudget")
            return {"GPU Budget", "Maximum share of the source frame interval used by interpolation.", 10.0, 90.0, false};
        if (name == "thermalProtection")
            return {"Thermal Protection", "Reduce output when the battery temperature crosses the configured limit."};
        if (name == "thermalHighC")
            return {"Thermal Limit", "Temperature at which generation is reduced.", 38.0, 55.0, false};
        if (name == "thermalLowC")
            return {"Thermal Resume", "Temperature below which full generation can resume.", 30.0, 54.0, false};
        return {};
    }
};
