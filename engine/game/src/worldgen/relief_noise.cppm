export module vw.game.worldgen:relief;
import :params;
import :world_settings;
import :biomes;
import :noise;
import :regions;

import std;

import vw.core;
import vw.world.content;
import vw.world;

export namespace vw::game {

struct column_shape {
    int32 surface      = 0;
    int32 bottom       = 0;
    float32 height     = 0.0F;
    uint8 biome        = 0;
    uint8 neighbour    = 0;
    float32 tone_share = 0.0F;

    [[nodiscard]] auto is_void() const -> bool {
        return bottom > surface;
    }
};

class relief_noise {
public:
    explicit relief_noise(terrain_params p, world_settings settings = {});

    [[nodiscard]] auto surface_height_at(int32 wx, int32 wz) const -> std::optional<int32>;
    [[nodiscard]] auto biome_at(int32 wx, int32 wz) const -> const terrain_biome&;
    [[nodiscard]] auto surface_color_at(int32 wx, int32 wz) const -> std::optional<color_id>;

    [[nodiscard]] auto shape_at(int32 wx, int32 wz) const -> column_shape;
    [[nodiscard]] auto paint_at(int32 wx, int32 wz, const column_shape& shape, float32 slope) const
        -> column_paint;
    [[nodiscard]] auto rock_color_at(int32 wy) const -> color_id;
    [[nodiscard]] auto color_at(int32 wy, int32 surface, const column_paint& paint) const -> voxel;
    [[nodiscard]] static auto slope_between(
        float32 west, float32 here, float32 east, float32 north, float32 south
    ) -> float32;

    [[nodiscard]] auto region_field_of(::vw::content::tile_coord tile) const
        -> std::shared_ptr<const region_field>;

    [[nodiscard]] auto get_regions() const -> const region_layout& {
        return regions_;
    }

    [[nodiscard]] auto params() const -> const terrain_params& {
        return params_;
    }

    [[nodiscard]] auto settings() const -> const world_settings& {
        return settings_;
    }

    [[nodiscard]] auto biomes() const -> std::span<const terrain_biome> {
        return biomes_;
    }

    [[nodiscard]] auto noise() const -> const perlin_noise& {
        return noise_;
    }

private:
    struct relief_sample {
        float64 height     = 0.0;
        uint8 biome        = 0;
        uint8 neighbour    = 0;
        float32 tone_share = 0.0F;
    };

    [[nodiscard]] auto climate_at(float64 x, float64 z) const -> biome_point;
    [[nodiscard]] auto relief_at(float64 x, float64 z) const -> relief_sample;

    terrain_params params_;
    world_settings settings_;
    std::vector<terrain_biome> biomes_;
    perlin_noise noise_;
    region_layout regions_;

    struct region_field_slot {
        std::mutex mutex;
        std::shared_ptr<const region_field> field;
    };
    static constexpr std::size_t kept_region_fields = 64;
    mutable std::mutex region_fields_mutex_;
    mutable std::unordered_map<::vw::content::tile_coord, std::shared_ptr<region_field_slot>>
        region_fields_;
    mutable std::deque<::vw::content::tile_coord> region_field_order_;
    uint64 instance_ = 0;
};

}  // namespace vw::game
