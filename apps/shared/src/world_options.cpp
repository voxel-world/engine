module vw.world_options;

import std;
import vw.core;
import vw.game.worldgen;

namespace vw {

auto world_options::base() const -> game::terrain_params {
    return settings.prototype ? game::prototype_terrain() : game::terrain_params{};
}

auto world_options_from(
    std::span<char*> args, world_options defaults
) -> std::expected<world_options, std::string> {
    auto& settings = defaults.settings;
    if (std::ranges::contains(args, std::string_view{"--prototype"})) {
        settings.prototype     = true;
        settings.region_radius = 1;
    }
    for (const std::string_view arg : args) {
        const auto split = arg.find('=');
        const auto key   = arg.substr(0, split);
        if (key != "--seed" && key != "--region-radius" && key != "--settings")
            continue;
        if (split == arg.npos || split + 1 == arg.size())
            return std::unexpected(std::format("Missing value for {}", key));
        const auto value = arg.substr(split + 1);
        if (key == "--settings") {
            defaults.file = value;
            continue;
        }
        if (key == "--region-radius" && value == "all") {
            settings.region_radius.reset();
            continue;
        }
        uint32 number     = 0;
        const auto end    = value.data() + value.size();
        const auto parsed = std::from_chars(value.data(), end, number);
        if (parsed.ec != std::errc{} || parsed.ptr != end)
            return std::unexpected(std::format("Invalid {}", arg));
        if (key == "--seed")
            settings.seed = number;
        else if (number <= static_cast<uint32>(game::region_registry::cell_reach))
            settings.region_radius = static_cast<int32>(number);
        else
            return std::unexpected(std::format("Invalid region radius {}", number));
    }
    return defaults;
}

}  // namespace vw
