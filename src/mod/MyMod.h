#pragma once

#include <mutex>
#include <optional>
#include <string_view>

#include "mod/Config.h"

#include <pl/Mod.hpp>

namespace levipack {

class LeviPackMod {
public:
    static LeviPackMod &instance();

    LeviPackMod();

    [[nodiscard]] ll::mod::NativeMod &getSelf() const { return mSelf; }

    bool load();
    bool enable();
    bool disable();
    bool unload();

private:
    ll::mod::NativeMod &mSelf;
    std::mutex mConfigMutex;
    ModConfig mConfig;
    std::optional<pl::config::ConfigFile<ModConfig>> mConfigFile;
    bool mModuleRegistered = false;

    static void onStatusToggle(std::string_view moduleId, bool enabled);
    void handleStatusToggle(std::string_view moduleId, bool enabled);
    void submitStatusOverlay(bool enabled);
    void unregisterMenuModule();
};

} // namespace levipack
