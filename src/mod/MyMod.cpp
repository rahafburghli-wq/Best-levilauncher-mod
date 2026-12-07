#include "mod/MyMod.h"

#include <array>
#include <filesystem>

#include <pl/Mod.hpp>
#include <pl/ModMenu.hpp>

namespace levipack {
namespace {

constexpr std::string_view kStatusModuleId = "levipack.status";

} // namespace

LeviPackMod &LeviPackMod::instance() {
    static LeviPackMod mod;
    return mod;
}

LeviPackMod::LeviPackMod() : mSelf(*ll::mod::NativeMod::current()) {}

bool LeviPackMod::load() {
    auto &self = getSelf();
    self.getLogger().info("Loading LeviPack {} for Android ARM64", self.getVersion());

    std::error_code ec;
    std::filesystem::create_directories(self.getDataDir(), ec);
    if (ec) {
        self.getLogger().error("Cannot create data directory: {}", ec.message());
        return false;
    }

    std::filesystem::create_directories(self.getConfigDir(), ec);
    if (ec) {
        self.getLogger().error("Cannot create config directory: {}", ec.message());
        return false;
    }

    mConfigFile.emplace();
    if (!mConfigFile->load()) {
        self.getLogger().error("Could not load LeviPack config");
        mConfigFile.reset();
        return false;
    }

    mConfig = mConfigFile->value();
    self.getLogger().info("LeviPack config loaded");
    return true;
}

bool LeviPackMod::enable() {
    auto &self = getSelf();

    // Hide the launcher-provided floating Menu shortcut that previously sat
    // over the middle of the screen. The actual Mod Menu API remains available.
    if (!pl::modmenu::setFloatingMenuButtonVisible(false)) {
        self.getLogger().warn("Could not hide the floating Menu shortcut");
    }

    const bool registered = pl::modmenu::ModuleBuilder(
        std::string(kStatusModuleId), "LeviPack Status")
        .modId(self.getId())
        .description("A lightweight diagnostic toggle used to verify the new client.")
        .defaultEnabled(mConfig.showStatusOverlay)
        .onToggle(onStatusToggle)
        .registerModule();

    if (!registered) {
        self.getLogger().error("Could not register LeviPack Status module");
        pl::modmenu::setFloatingMenuButtonVisible(true);
        return false;
    }

    mModuleRegistered = true;
    submitStatusOverlay(mConfig.showStatusOverlay);
    self.getLogger().info("LeviPack enabled; central floating Menu shortcut hidden");
    return true;
}

bool LeviPackMod::disable() {
    unregisterMenuModule();
    pl::modmenu::setFloatingMenuButtonVisible(true);
    getSelf().getLogger().info("LeviPack disabled");
    return true;
}

bool LeviPackMod::unload() {
    unregisterMenuModule();
    pl::modmenu::setFloatingMenuButtonVisible(true);

    {
        std::lock_guard lock(mConfigMutex);
        mConfigFile.reset();
    }

    getSelf().getLogger().info("LeviPack unloaded");
    return true;
}

void LeviPackMod::onStatusToggle(std::string_view moduleId, bool enabled) {
    instance().handleStatusToggle(moduleId, enabled);
}

void LeviPackMod::handleStatusToggle(std::string_view moduleId, bool enabled) {
    if (moduleId != kStatusModuleId)
        return;

    {
        std::lock_guard lock(mConfigMutex);
        mConfig.showStatusOverlay = enabled;
        if (mConfigFile) {
            mConfigFile->value() = mConfig;
            if (!mConfigFile->save()) {
                getSelf().getLogger().warn("Could not save status-overlay setting");
            }
        }
    }

    submitStatusOverlay(enabled);
    getSelf().getLogger().info("Status overlay {}", enabled ? "enabled" : "disabled");
}

void LeviPackMod::submitStatusOverlay(bool enabled) {
    if (!enabled) {
        pl::modmenu::submitDrawCommands(kStatusModuleId, {});
        return;
    }

    const std::array commands{
        pl::modmenu::DrawCommand{
            pl::modmenu::DrawCommandType::Text,
            18.0f, 18.0f,
            0.0f, 0.0f,
            0.0f, 0.0f,
            0xFFFFFFFFu,
            17.0f,
            "LeviPack loaded",
            {},
            {}
        }
    };
    pl::modmenu::submitDrawCommands(kStatusModuleId, commands);
}

void LeviPackMod::unregisterMenuModule() {
    if (mModuleRegistered) {
        pl::modmenu::submitDrawCommands(kStatusModuleId, {});
        pl::modmenu::unregisterModule(kStatusModuleId);
        mModuleRegistered = false;
    }
}

} // namespace levipack
