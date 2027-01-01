export module vw.game.worldgen:tile_builder;
import :params;
import :world_settings;
import :biomes;
import :relief;
import :flora;

import std;

import vw.core;
import vw.world.content;
import vw.world;

export namespace vw::game {

// см. docs/architecture/world.md#генерация-мира
class overworld_tile_builder final : public ecs::tile_builder {
public:
    explicit overworld_tile_builder(terrain_params p, world_settings settings = {});
    explicit overworld_tile_builder(std::shared_ptr<const relief_noise> relief);

    auto build_column(ecs::terrain_context& ctx) const -> void override;

    [[nodiscard]] auto relief() const -> const relief_noise& {
        return *relief_;
    }

private:
    struct column_profile {
        static constexpr int32 size   = ::vw::content::chunk_volume::side;
        static constexpr int32 apron  = 1;
        static constexpr int32 stride = size + (2 * apron);
        static constexpr int32 page   = 8;
        static constexpr int32 pages  = size / page;

        std::array<int32, stride * stride> surface{};
        std::array<float32, stride * stride> height{};
        std::array<int32, size * size> bottom{};
        std::array<column_paint, size * size> paint{};

        std::array<int32, pages * pages> page_min_rock{};
        std::array<int32, pages * pages> page_max_surface{};
        std::array<int32, pages * pages> page_min_bottom{};
        std::array<int32, pages * pages> page_max_bottom{};

        int32 max_surface = 0;
        int32 min_bottom  = 0;
        int32 max_bottom  = std::numeric_limits<int32>::lowest();
        int32 min_rock    = std::numeric_limits<int32>::max();
        bool any_void     = false;

        int32 voxels_per_cell = 1;

        [[nodiscard]] static auto ring_index(
            int32 x, int32 z
        ) -> int32 {
            return ((x + apron) * stride) + (z + apron);
        }

        [[nodiscard]] auto cell_of(
            int32 world_y
        ) const -> int32 {
            const int32 towards_zero = world_y / voxels_per_cell;
            const bool below         = world_y < 0 && (world_y % voxels_per_cell) != 0;
            return below ? towards_zero - 1 : towards_zero;
        }
    };

    using patch_list    = std::vector<::vw::content::ground_patch>;
    using plant_footing = std::bitset<static_cast<std::size_t>(64 * 64)>;

    [[nodiscard]] static auto patches_near_(const ecs::terrain_context& ctx) -> patch_list;
    [[nodiscard]] static auto level_ground_(
        column_shape shape, int32 wx, int32 wz, ground_patches patches
    ) -> column_shape;
    [[nodiscard]] auto sample_column_(
        int32 cx, int32 cz, int32 voxels_per_cell, ground_patches patches
    ) const -> column_profile;
    [[nodiscard]] auto cover_of_(
        const ecs::terrain_context& ctx,
        int32 chunk_y,
        const column_profile& profile,
        const ::vw::content::model_draft& voxels,
        const plant_footing& footing
    ) const -> ::vw::content::cover_layer;

    auto build_chunk_(
        ecs::terrain_context& ctx,
        int32 chunk_y,
        const column_profile& profile,
        std::span<const placed_plant> plants,
        const plant_footing& footing
    ) const -> void;

    [[nodiscard]] static auto footing_of_(
        int32 cx, int32 cz, const column_profile& profile, std::span<const placed_plant> plants
    ) -> plant_footing;
    static auto plant_chunk_(
        ::vw::content::model_draft& voxels, vec3i base, std::span<const placed_plant> plants
    ) -> void;

    std::shared_ptr<const relief_noise> relief_;
    flora flora_;
};

}  // namespace vw::game
