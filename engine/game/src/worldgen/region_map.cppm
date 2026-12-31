export module vw.game.worldgen:regions;
import :noise;

import std;

import vw.core;
import vw.world.content;
import vw.world;

export namespace vw::game {

class region_layout;

struct region_sample {
    vec2i cell{};
    float64 site_x        = 0.0;
    float64 site_z        = 0.0;
    float64 edge_distance = 0.0;
};

class region_map {
public:
    static constexpr int32 core_half_voxels = 6 * ::vw::content::region_cell_voxels;

    struct params {
        uint32 seed            = 42;
        float64 spacing_voxels = 2048.0;
        float64 jitter         = 0.35;
        float64 warp_voxels    = 60.0;
        float64 warp_frequency = 0.004;
        float64 stretch        = 0.65;
        bool prototype         = false;
    };

    explicit region_map(params p);

    [[nodiscard]] auto cell_at(float64 x, float64 z) const -> vec2i;
    [[nodiscard]] auto sample(float64 x, float64 z) const -> region_sample;
    [[nodiscard]] auto site_of(vec2i cell) const -> std::pair<float64, float64>;
    [[nodiscard]] auto anchor_of(vec2i cell) const -> vec2i;

    [[nodiscard]] static auto is_home(
        vec2i cell
    ) -> bool {
        return cell.x == 0 && cell.y == 0;
    }

    [[nodiscard]] auto get_params() const -> const params& {
        return params_;
    }

private:
    friend class region_layout;
    struct growth_grid;

    [[nodiscard]] auto nearest_(float64 x, float64 z, bool measure_edge) const -> region_sample;

    params params_;
    perlin_noise warp_;
    std::shared_ptr<const growth_grid> growth_;
};

enum class region_kind : uint8 { empty, land };

struct region_desc {
    region_kind kind = region_kind::empty;
    vec2i cell{};

    auto operator==(const region_desc&) const -> bool = default;
};

// см. docs/architecture/world.md#регионы
class region_registry {
public:
    static constexpr int32 cell_reach = 127;

    explicit region_registry(std::optional<int32> region_radius);

    [[nodiscard]] static auto id_of(vec2i cell) -> ::vw::content::region_id;
    [[nodiscard]] static auto cell_of(::vw::content::region_id id) -> std::optional<vec2i>;

    [[nodiscard]] auto kind_of(vec2i cell) const -> region_kind;
    [[nodiscard]] auto describe(::vw::content::region_id id) const -> region_desc;

private:
    std::optional<int32> region_radius_;
};

struct region_field {
    static constexpr int32 margin = 16;
    static constexpr int32 side   = ::vw::content::region_raster_side + (2 * margin);

    vec2i first_cell{};
    std::vector<::vw::content::region_id> ids;

    [[nodiscard]] auto region_at(int32 wx, int32 wz) const -> ::vw::content::region_id;
    [[nodiscard]] auto raster() const -> ::vw::content::region_raster;
};

class region_layout {
public:
    region_layout(region_map::params map, std::optional<int32> region_radius);

    [[nodiscard]] auto region_at(float64 x, float64 z) const -> ::vw::content::region_id;
    [[nodiscard]] auto raster(::vw::content::tile_coord tile) const -> ::vw::content::region_raster;
    [[nodiscard]] auto field(::vw::content::tile_coord tile) const -> region_field;

    [[nodiscard]] auto registry() const -> const region_registry& {
        return registry_;
    }

    [[nodiscard]] auto map() const -> const region_map& {
        return map_;
    }

private:
    [[nodiscard]] auto cell_region_(vec2i raster_cell) const -> ::vw::content::region_id;

    region_map map_;
    region_registry registry_;
    float64 reach_voxels_;
};

}  // namespace vw::game
