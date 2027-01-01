export module vw.game.world_options;

import std;
import vw.core;
import vw.game.worldgen;

export namespace vw::game {

struct world_options {
    world_settings settings;
    std::filesystem::path file;
    [[nodiscard]] auto base() const -> terrain_params;
};

[[nodiscard]] auto world_options_from(std::span<char*> args, world_options defaults = {})
    -> std::expected<world_options, std::string>;

}  // namespace vw::game
