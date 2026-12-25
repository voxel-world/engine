export module vw.game.worldgen:trees;
import :biomes;

import std;

import vw.core;
import vw.world.content;
import vw.world;

export namespace vw::game {

inline constexpr int32 tree_root_depth = 2;

struct plant_voxel {
    vec3i offset{};
    voxel look;
};

// см. docs/architecture/world.md#мировая-сетка
struct plant_shape {
    std::vector<plant_voxel> voxels;
    vec3i min{};
    vec3i max{};
};

[[nodiscard]] auto grow_tree(
    const tree_species& species, uint64 seed, uint8 quarter_turns, voxel bark, voxel leaves
) -> plant_shape;

}  // namespace vw::game
