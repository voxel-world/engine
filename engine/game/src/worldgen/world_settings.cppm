export module vw.game.worldgen:world_settings;

import std;

import vw.core;

export namespace vw::game {

struct world_settings {
    uint32 seed                        = 42;
    std::optional<int32> region_radius = 0;
    bool prototype                     = false;
};

}  // namespace vw::game
