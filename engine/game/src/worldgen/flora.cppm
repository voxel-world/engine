export module vw.game.worldgen:flora;
import :params;
import :biomes;
import :relief;
import :trees;

import std;

import vw.core;
import vw.world.content;
import vw.world;

export namespace vw::game {

struct placed_plant {
    uint64 id = 0;
    vec3i root{};
    std::shared_ptr<const plant_shape> shape;
};

using ground_patches = std::span<const ::vw::content::ground_patch>;

// см. docs/architecture/world.md#мировая-сетка
class flora {
public:
    explicit flora(std::shared_ptr<const relief_noise> relief);

    [[nodiscard]] auto tree_root(vec2i cell, ground_patches cleared) const -> std::optional<vec3i>;

    [[nodiscard]] auto plants_near(int32 cx, int32 cz, ground_patches cleared) const
        -> std::vector<placed_plant>;

private:
    struct plant_candidate {
        vec3i root{};
        uint64 id   = 0;
        uint8 biome = 0;
        uint8 turns = 0;
    };

    [[nodiscard]] auto plant_candidate_(vec2i cell, ground_patches cleared) const
        -> std::optional<plant_candidate>;
    [[nodiscard]] auto grow_plant_(const plant_candidate& candidate) const -> plant_shape;
    [[nodiscard]] auto grown_plant_(const plant_candidate& candidate) const
        -> std::shared_ptr<const plant_shape>;
    [[nodiscard]] auto reach_of_(const plant_candidate& candidate) const -> int32;

    std::shared_ptr<const relief_noise> relief_;
    mutable std::mutex grown_mutex_;
    mutable std::unordered_map<uint64, std::shared_ptr<const plant_shape>> grown_;
};

}  // namespace vw::game
