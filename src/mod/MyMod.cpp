#include "mod/MyMod.h"

#include "framegen/FrameGenerationBridge.h"

#include <algorithm>
#include <cerrno>
#include <cstdlib>
#include <filesystem>
#include <string>

#include <pl/Mod.hpp>
#include <pl/ModMenu.hpp>
#include <pl/ModMenuConfig.hpp>

namespace levipack {
namespace {

constexpr std::string_view kFrameGenerationModuleId = "levipack.frame_generation";

int parseInt(std::string_view value, int fallback) {
    std::string text(value);
    char *end = nullptr;
    errno = 0;
    const long parsed = std::strtol(text.c_str(), &end, 10);
    if (end == text.c_str() || *end != '\0' || errno == ERANGE)
        return fallback;
    if (parsed < -100000 || parsed > 100000)
        return fallback;
    return static_cast<int>(parsed);
}

bool parseBool(std::string_view value, bool fallback) {
    if (value == "true" || value == "1" || value == "on" || value == "enabled")
        return true;
    if (value == "false" || value == "0" || value == "off" || value == "disabled")
        return false;
    return fallback;
}

void normalizeConfig(ModConfig &config) {
    config.version = 2;
    config.multiplier = std::clamp(config.multiplier, 2, 8);
    config.flowSide = std::clamp(config.flowSide, 96, 240);
    config.gpuBudget = std::clamp(config.gpuBudget, 10, 90);
    config.thermalHighC = std::clamp(config.thermalHighC, 38, 55);
    config.thermalLowC = std::clamp(config.thermalLowC, 30, config.thermalHighC - 1);
}


bool registerFrameGenerationConfigSchema(const ModConfig &config) {
    using namespace pl::modmenu;

    ConfigSchemaBuilder schema;
    schema.category("frame-generation", "Frame Generation")
          .defaultCategory("frame-generation");

    ConfigNodeV2 multiplier;
    multiplier.id = "multiplier";
    multiplier.key = "multiplier";
    multiplier.category = "frame-generation";
    multiplier.title = "Frame Multiplier";
    multiplier.description = "Choose the generated output multiplier. The display refresh rate and GPU capacity still limit the actual output.";
    multiplier.type = ConfigControlTypeV2::Choice;
    multiplier.choiceStyle = ConfigChoiceStyleV2::Chips;
    multiplier.defaultValue = std::to_string(config.multiplier);
    multiplier.currentValue = std::to_string(config.multiplier);
    multiplier.hasCurrentValue = true;
    for (int value = 2; value <= 8; ++value) {
        ConfigOptionV2 option;
        option.value = std::to_string(value);
        option.label = option.value + "x";
        multiplier.options.push_back(std::move(option));
    }
    schema.node(std::move(multiplier));

    const auto addNode = [&schema](std::string key, std::string title,
                                   std::string description, ConfigControlTypeV2 type,
                                   std::string value, std::string minValue = {},
                                   std::string maxValue = {}, std::string step = {},
                                   std::string unit = {}) {
        ConfigNodeV2 node;
        node.id = key;
        node.key = std::move(key);
        node.category = "frame-generation";
        node.title = std::move(title);
        node.description = std::move(description);
        node.type = type;
        node.defaultValue = value;
        node.currentValue = std::move(value);
        node.hasCurrentValue = true;
        node.minValue = std::move(minValue);
        node.maxValue = std::move(maxValue);
        node.step = std::move(step);
        node.unit = std::move(unit);
        schema.node(std::move(node));
    };

    addNode("flowSide", "Optical Flow Resolution",
            "Lower values reduce interpolation GPU work.",
            ConfigControlTypeV2::SliderInt, std::to_string(config.flowSide),
            "96", "240", "1", "px");
    addNode("adaptiveQuality", "Adaptive Quality",
            "Automatically lower interpolation work when the GPU is busy.",
            ConfigControlTypeV2::Toggle,
            config.adaptiveQuality ? "true" : "false");
    addNode("gpuBudget", "GPU Budget",
            "Target maximum share of the source frame interval used by interpolation.",
            ConfigControlTypeV2::SliderInt, std::to_string(config.gpuBudget),
            "10", "90", "1", "%");
    addNode("thermalProtection", "Thermal Protection",
            "Reduce or pause generated frames when the phone gets too hot.",
            ConfigControlTypeV2::Toggle,
            config.thermalProtection ? "true" : "false");
    addNode("thermalHighC", "Thermal Limit",
            "Temperature at which frame generation is reduced.",
            ConfigControlTypeV2::SliderInt, std::to_string(config.thermalHighC),
            "38", "55", "1", "°C");
    addNode("thermalLowC", "Thermal Resume",
            "Temperature below which full generation can resume.",
            ConfigControlTypeV2::SliderInt, std::to_string(config.thermalLowC),
            "30", std::to_string(config.thermalHighC - 1), "1", "°C");

    return pl::modmenu::setConfigSchemaJson(kFrameGenerationModuleId, schema.toJson());
}

} // namespace

LeviPackMod &LeviPackMod::instance() {
    static LeviPackMod mod;
    return mod;
}

LeviPackMod::LeviPackMod() : mSelf(*ll::mod::NativeMod::current()) {}

bool LeviPackMod::load() {
    auto &self = getSelf();
    std::error_code ec;
    std::filesystem::create_directories(self.getDataDir(), ec);
    if (ec) {
        self.getLogger().error("Cannot create LeviPack data directory: {}", ec.message());
        return false;
    }
    std::filesystem::create_directories(self.getConfigDir(), ec);
    if (ec) {
        self.getLogger().error("Cannot create LeviPack config directory: {}", ec.message());
        return false;
    }

    std::lock_guard lock(mConfigMutex);
    mConfigFile.emplace();
    if (!mConfigFile->load()) {
        self.getLogger().error("Could not load LeviPack settings");
        mConfigFile.reset();
        return false;
    }

    mConfig = mConfigFile->value();
    normalizeConfig(mConfig);
    mConfigFile->value() = mConfig;
    if (!mConfigFile->save()) {
        self.getLogger().warn("Could not persist normalized LeviPack settings");
    }

    self.getLogger().info("LeviPack Frame Generation settings loaded");
    return true;
}

bool LeviPackMod::enable() {
    auto &self = getSelf();

    // Remove the launcher-provided floating shortcut from the middle of the screen.
    if (!pl::modmenu::setFloatingMenuButtonVisible(false)) {
        self.getLogger().warn("Could not hide the floating Menu shortcut");
    }

    ModConfig snapshot;
    {
        std::lock_guard lock(mConfigMutex);
        snapshot = mConfig;
    }

    const bool registered = pl::modmenu::ModuleBuilder(
        std::string(kFrameGenerationModuleId), "Frame Generation")
        .modId(self.getId())
        .description("Vulkan optical-flow frame interpolation with a requested maximum of up to 8x. Actual output is limited by display refresh, source FPS and GPU load.")
        .defaultEnabled(snapshot.frameGenerationEnabled)
        .config("multiplier", "Maximum Multiplier", pl::modmenu::ConfigType::SliderInt,
                std::to_string(snapshot.multiplier), "2", "8")
        .config("flowSide", "Optical Flow Resolution", pl::modmenu::ConfigType::SliderInt,
                std::to_string(snapshot.flowSide), "96", "240")
        .config("adaptiveQuality", "Adaptive Quality", pl::modmenu::ConfigType::Toggle,
                snapshot.adaptiveQuality ? "true" : "false")
        .config("gpuBudget", "GPU Budget", pl::modmenu::ConfigType::SliderInt,
                std::to_string(snapshot.gpuBudget), "10", "90")
        .config("thermalProtection", "Thermal Protection", pl::modmenu::ConfigType::Toggle,
                snapshot.thermalProtection ? "true" : "false")
        .config("thermalHighC", "Thermal Limit (°C)", pl::modmenu::ConfigType::SliderInt,
                std::to_string(snapshot.thermalHighC), "38", "55")
        .config("thermalLowC", "Thermal Resume (°C)", pl::modmenu::ConfigType::SliderInt,
                std::to_string(snapshot.thermalLowC), "30", "54")
        .onToggle(onFrameGenerationToggle)
        .onConfigChanged(onConfigChanged)
        .registerModule();

    if (!registered) {
        self.getLogger().error("Could not register Frame Generation in Mod Menu");
        pl::modmenu::setFloatingMenuButtonVisible(true);
        return false;
    }

    mModuleRegistered = true;
    if (!registerFrameGenerationConfigSchema(snapshot)) {
        self.getLogger().warn("Could not register the 2x-8x choice controls; using the integer slider fallback");
    }
    applyFrameGenerationConfig();

    if (snapshot.frameGenerationEnabled) {
        framegen::setEnabled(true);
    } else {
        framegen::setEnabled(false);
    }

    self.getLogger().info("LeviPack enabled; Frame Generation is {}", snapshot.frameGenerationEnabled ? "on" : "off");
    return true;
}

bool LeviPackMod::disable() {
    framegen::setEnabled(false);
    unregisterMenuModule();
    pl::modmenu::setFloatingMenuButtonVisible(true);
    getSelf().getLogger().info("LeviPack disabled");
    return true;
}

bool LeviPackMod::unload() {
    framegen::setEnabled(false);
    unregisterMenuModule();
    pl::modmenu::setFloatingMenuButtonVisible(true);

    std::lock_guard lock(mConfigMutex);
    mConfigFile.reset();
    getSelf().getLogger().info("LeviPack unloaded");
    return true;
}

void LeviPackMod::onFrameGenerationToggle(std::string_view moduleId, bool enabled) {
    instance().handleFrameGenerationToggle(moduleId, enabled);
}

void LeviPackMod::onConfigChanged(std::string_view moduleId, std::string_view key,
                                  std::string_view value) {
    instance().handleConfigChanged(moduleId, key, value);
}

void LeviPackMod::handleFrameGenerationToggle(std::string_view moduleId, bool enabled) {
    if (moduleId != kFrameGenerationModuleId)
        return;

    {
        std::lock_guard lock(mConfigMutex);
        mConfig.frameGenerationEnabled = enabled;
        if (mConfigFile) {
            mConfigFile->value() = mConfig;
            saveConfigLocked();
        }
    }

    framegen::setEnabled(enabled);
    getSelf().getLogger().info("Frame Generation {}", enabled ? "enabled" : "paused");
}

void LeviPackMod::handleConfigChanged(std::string_view moduleId, std::string_view key,
                                      std::string_view value) {
    if (moduleId != kFrameGenerationModuleId || key.empty())
        return;

    {
        std::lock_guard lock(mConfigMutex);
        if (!mConfigFile)
            return;

        if (key == "multiplier") {
            mConfig.multiplier = std::clamp(parseInt(value, mConfig.multiplier), 2, 8);
        } else if (key == "flowSide") {
            mConfig.flowSide = std::clamp(parseInt(value, mConfig.flowSide), 96, 240);
        } else if (key == "adaptiveQuality") {
            mConfig.adaptiveQuality = parseBool(value, mConfig.adaptiveQuality);
        } else if (key == "gpuBudget") {
            mConfig.gpuBudget = std::clamp(parseInt(value, mConfig.gpuBudget), 10, 90);
        } else if (key == "thermalProtection") {
            mConfig.thermalProtection = parseBool(value, mConfig.thermalProtection);
        } else if (key == "thermalHighC") {
            mConfig.thermalHighC = std::clamp(parseInt(value, mConfig.thermalHighC), 38, 55);
        } else if (key == "thermalLowC") {
            mConfig.thermalLowC = std::clamp(parseInt(value, mConfig.thermalLowC), 30, mConfig.thermalHighC - 1);
        } else {
            return;
        }

        normalizeConfig(mConfig);
        mConfigFile->value() = mConfig;
        saveConfigLocked();
    }

    applyFrameGenerationConfig();
}

void LeviPackMod::applyFrameGenerationConfig() {
    ModConfig snapshot;
    {
        std::lock_guard lock(mConfigMutex);
        snapshot = mConfig;
    }
    framegen::configure(snapshot.multiplier, snapshot.flowSide,
                        snapshot.adaptiveQuality, snapshot.gpuBudget,
                        snapshot.thermalProtection, snapshot.thermalHighC,
                        snapshot.thermalLowC);
}

bool LeviPackMod::saveConfigLocked() {
    if (!mConfigFile)
        return false;
    const bool saved = mConfigFile->save();
    if (!saved) {
        getSelf().getLogger().warn("Could not save LeviPack settings");
    }
    return saved;
}

void LeviPackMod::unregisterMenuModule() {
    if (mModuleRegistered) {
        pl::modmenu::unregisterModule(kFrameGenerationModuleId);
        mModuleRegistered = false;
    }
}

} // namespace levipack
