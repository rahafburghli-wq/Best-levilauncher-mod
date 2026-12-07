#pragma once

#include <string_view>

#include <pl/Config.hpp>

namespace levipack {

struct ModConfig {
    int version = 1;
    bool showStatusOverlay = false;
};

nlohmann::json makeDefaultConfigJson();
nlohmann::json makeConfigSchemaJson();

} // namespace levipack

template <> struct pl::config::Schema<levipack::ModConfig> {
    static constexpr std::string_view title = "LeviPack";
    static constexpr std::string_view description =
        "Base settings for the LeviPack Android client.";

    static constexpr pl::config::FieldSchema field(std::string_view name) {
        if (name == "version")
            return {.title = "Version", .readOnly = true};
        if (name == "showStatusOverlay")
            return {
                .title = "Show Status Overlay",
                .description = "Displays a small diagnostic label while enabled."
            };
        return {};
    }
};
