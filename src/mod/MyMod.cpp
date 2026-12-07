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

namespace ultraframgen {
namespace {

constexpr std::string_view kFrameGenerationModuleId = "ultraframgen.frame_generation";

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
    config.version = 4;
    config.multiplier = std::clamp(config.multiplier, 2, 8);
    config.flowSide = std::clamp(config.flowSide, 96, 240);
    config.gpuBudget = std::clamp(config.gpuBudget, 10, 90);
    config.thermalHighC = std::clamp(config.thermalHighC, 38, 55);
    config.thermalLowC = std::clamp(config.thermalLowC, 30, config.thermalHighC - 1);
}


bool registerFrameGenerationConfigSchema(const ModConfig &config, const std::string &deviceSummary) {
    using namespace pl::modmenu;

    ConfigSchemaBuilder schema;
    schema.category("frame-generation", "Frame Generation")
          .defaultCategory("frame-generation");

    ConfigNodeV2 multiplier;
    multiplier.id = "multiplier";
    multiplier.key = "multiplier";
    multiplier.category = "frame-generation";
    multiplier.title = "Frame Multiplier";
    multiplier.description = "Set the maximum ceiling from 2x to 8x. Auto Optimize may select a lower safe value for your detected phone; turn Auto Optimize off to use your selection directly.";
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

    ConfigNodeV2 autoOptimize;
    autoOptimize.id = "auto-optimize";
    autoOptimize.key = "autoOptimize";
    autoOptimize.category = "frame-generation";
    autoOptimize.title = "Auto Optimize";
    autoOptimize.description = "Detects your phone and selects a starting profile. Runtime GPU and thermal governors adapt workload while playing.";
    autoOptimize.type = ConfigControlTypeV2::Toggle;
    autoOptimize.defaultValue = config.autoOptimize ? "true" : "false";
    autoOptimize.currentValue = autoOptimize.defaultValue;
    autoOptimize.hasCurrentValue = true;
    schema.node(std::move(autoOptimize));

    ConfigNodeV2 device;
    device.id = "detected-device";
    device.category = "frame-generation";
    device.title = "Detected Device";
    device.description = deviceSummary;
    device.type = ConfigControlTypeV2::Info;
    schema.node(std::move(device));

    return pl::modmenu::setConfigSchemaJson(kFrameGenerationModuleId, schema.toJson());
}

} // namespace

UltraFramGenMod &UltraFramGenMod::instance() {
    static UltraFramGenMod mod;
    return mod;
}

UltraFramGenMod::UltraFramGenMod() : mSelf(*ll::mod::NativeMod::current()) {}

bool UltraFramGenMod::load() {
    auto &self = getSelf();
    std::error_code ec;
    std::filesystem::create_directories(self.getDataDir(), ec);
    if (ec) {
        self.getLogger().error("Cannot create UltraFramGen data directory: {}", ec.message());
        return false;
    }
    std::filesystem::create_directories(self.getConfigDir(), ec);
    if (ec) {
        self.getLogger().error("Cannot create UltraFramGen config directory: {}", ec.message());
        return false;
    }

    std::lock_guard lock(mConfigMutex);
    mConfigFile.emplace();
    if (!mConfigFile->load()) {
        self.getLogger().error("Could not load UltraFramGen settings");
        mConfigFile.reset();
        return false;
    }

    mConfig = mConfigFile->value();
    normalizeConfig(mConfig);

    // Experimental render hooks must never be restored automatically after
    // an app restart or a package update. Require a deliberate in-game toggle.
    if (mConfig.frameGenerationEnabled) {
        mConfig.frameGenerationEnabled = false;
        self.getLogger().warn("Frame Generation reset to OFF at startup; enable it manually only when testing");
    }
    if (!framegen::isDeviceCandidate()) {
        // A previous install may have persisted Frame Generation as enabled.
        // Clear it before module registration so old settings cannot start
        // unsupported render hooks during world entry.
        mConfig.frameGenerationEnabled = false;
        self.getLogger().warn("Frame Generation forced off: no Qualcomm/Adreno or experimental Mali-G57 backend was detected");
    }
    mConfigFile->value() = mConfig;
    if (!mConfigFile->save()) {
        self.getLogger().warn("Could not persist normalized UltraFramGen settings");
    }

    self.getLogger().info("UltraFramGen Frame Generation settings loaded");
    return true;
}

bool UltraFramGenMod::enable() {
    auto &self = getSelf();

    // Do not change LeviLauncher's own menu or floating-button visibility.
    // UltraFramGen only registers its own module below.

    ModConfig snapshot;
    {
        std::lock_guard lock(mConfigMutex);
        snapshot = mConfig;
    }

    const bool deviceCandidate = framegen::isDeviceCandidate();
    const bool registered = pl::modmenu::ModuleBuilder(
        std::string(kFrameGenerationModuleId), "Frame Generation")
        .modId(self.getId())
        .description(deviceCandidate
            ? "Frame interpolation with automatic device detection. On Mali-G57, Vulkan/WFG/AHardwareBuffer are tested before capture hooks are installed and the first build is limited to 2x."
            : "No compatible frame-generation backend was detected for this GPU/SoC; renderer hooks will remain disabled.")
        .defaultEnabled(false)
        .config("autoOptimize", "Auto Optimize", pl::modmenu::ConfigType::Toggle,
                snapshot.autoOptimize ? "true" : "false")
        .config("multiplier", "Maximum Multiplier", pl::modmenu::ConfigType::SliderInt,
                std::to_string(snapshot.multiplier), "2", "8")
        .onToggle(onFrameGenerationToggle)
        .onConfigChanged(onConfigChanged)
        .registerModule();

    if (!registered) {
        self.getLogger().error("Could not register Frame Generation in Mod Menu");
        return false;
    }

    mModuleRegistered = true;
    // Reset LeviLauncher's independently persisted Mod Menu toggle as well.
    pl::modmenu::setModuleEnabled(kFrameGenerationModuleId, false);
    if (!registerFrameGenerationConfigSchema(snapshot, framegen::deviceProfileSummary(snapshot.multiplier, snapshot.autoOptimize))) {
        self.getLogger().warn("Could not register the 2x-8x choice controls; using the integer slider fallback");
    }
    applyFrameGenerationConfig();

    if (snapshot.frameGenerationEnabled && !framegen::setEnabled(true)) {
        snapshot.frameGenerationEnabled = false;
        std::lock_guard lock(mConfigMutex);
        mConfig.frameGenerationEnabled = false;
        if (mConfigFile) {
            mConfigFile->value() = mConfig;
            saveConfigLocked();
        }
    } else if (!snapshot.frameGenerationEnabled) {
        framegen::setEnabled(false);
    }

    registerFrameGenerationConfigSchema(
        snapshot, framegen::deviceProfileSummary(snapshot.multiplier, snapshot.autoOptimize));
    self.getLogger().info("UltraFramGen enabled; Frame Generation is {}", snapshot.frameGenerationEnabled ? "on" : "off");
    return true;
}

bool UltraFramGenMod::disable() {
    framegen::setEnabled(false);
    unregisterMenuModule();
    getSelf().getLogger().info("UltraFramGen disabled");
    return true;
}

bool UltraFramGenMod::unload() {
    framegen::setEnabled(false);
    unregisterMenuModule();

    std::lock_guard lock(mConfigMutex);
    mConfigFile.reset();
    getSelf().getLogger().info("UltraFramGen unloaded");
    return true;
}

void UltraFramGenMod::onFrameGenerationToggle(std::string_view moduleId, bool enabled) {
    instance().handleFrameGenerationToggle(moduleId, enabled);
}

void UltraFramGenMod::onConfigChanged(std::string_view moduleId, std::string_view key,
                                  std::string_view value) {
    instance().handleConfigChanged(moduleId, key, value);
}

void UltraFramGenMod::handleFrameGenerationToggle(std::string_view moduleId, bool enabled) {
    if (moduleId != kFrameGenerationModuleId)
        return;

    if (!framegen::setEnabled(enabled)) {
        enabled = false;
        getSelf().getLogger().warn("Frame Generation start rejected by the GPU/Vulkan preflight; Minecraft render hooks were not installed");
    }

    ModConfig snapshot;
    {
        std::lock_guard lock(mConfigMutex);
        mConfig.frameGenerationEnabled = enabled;
        if (mConfigFile) {
            mConfigFile->value() = mConfig;
            saveConfigLocked();
        }
        snapshot = mConfig;
    }
    registerFrameGenerationConfigSchema(
        snapshot, framegen::deviceProfileSummary(snapshot.multiplier, snapshot.autoOptimize));
    getSelf().getLogger().info("Frame Generation {}", enabled ? "enabled" : "paused");
}

void UltraFramGenMod::handleConfigChanged(std::string_view moduleId, std::string_view key,
                                      std::string_view value) {
    if (moduleId != kFrameGenerationModuleId || key.empty())
        return;

    {
        std::lock_guard lock(mConfigMutex);
        if (!mConfigFile)
            return;

        if (key == "multiplier") {
            mConfig.multiplier = std::clamp(parseInt(value, mConfig.multiplier), 2, 8);
        } else if (key == "autoOptimize") {
            mConfig.autoOptimize = parseBool(value, mConfig.autoOptimize);
        } else {
            return;
        }

        normalizeConfig(mConfig);
        mConfigFile->value() = mConfig;
        saveConfigLocked();
    }

    applyFrameGenerationConfig();

    ModConfig snapshot;
    {
        std::lock_guard lock(mConfigMutex);
        snapshot = mConfig;
    }
    registerFrameGenerationConfigSchema(
        snapshot, framegen::deviceProfileSummary(snapshot.multiplier, snapshot.autoOptimize));
}

void UltraFramGenMod::applyFrameGenerationConfig() {
    ModConfig snapshot;
    {
        std::lock_guard lock(mConfigMutex);
        snapshot = mConfig;
    }
    framegen::configure(snapshot.multiplier, snapshot.autoOptimize);
}

bool UltraFramGenMod::saveConfigLocked() {
    if (!mConfigFile)
        return false;
    const bool saved = mConfigFile->save();
    if (!saved) {
        getSelf().getLogger().warn("Could not save UltraFramGen settings");
    }
    return saved;
}

void UltraFramGenMod::unregisterMenuModule() {
    if (mModuleRegistered) {
        pl::modmenu::unregisterModule(kFrameGenerationModuleId);
        mModuleRegistered = false;
    }
}

} // namespace ultraframgen
