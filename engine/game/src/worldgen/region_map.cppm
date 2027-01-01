export module vw.game.worldgen:regions;
import :noise;

import std;

import vw.core;
import vw.world.content;
import vw.world;

export namespace vw::game {

class region_layout;

struct region_address {
    int32 ring                                                            = 0;
    int32 sector                                                          = 0;
    auto operator<=>(const region_address&) const -> std::strong_ordering = default;
};

struct region_cell {
    ::vw::content::region_id id{};
    ::vw::content::region_id owner{};
    region_address address{};
    vec2i centre{};
    uint32 area = 0;
};

struct region_info {
    ::vw::content::region_id id{};
    region_address address{};
    uint32 area        = 0;
    float64 difficulty = 0;
    std::vector<::vw::content::region_id> members;
    std::vector<::vw::content::region_id> neighbours;
};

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
        uint32 seed              = 42;
        float64 spacing_voxels   = 2048.0;
        float64 jitter           = 0.35;
        float64 warp_voxels      = 60.0;
        float64 warp_frequency   = 0.004;
        float64 stretch          = 0.65;
        bool prototype           = false;
        float64 ring_density     = 6.0;
        float64 count_variation  = 0.8;
        float64 radial_jitter    = 0.35;
        float64 size_variation   = 0.6;
        float64 bend             = 0.7;
        float64 merge_chance     = 0.4;
        float64 cross_ring_merge = 0.6;
        int32 merge_limit        = 3;
    };

    explicit region_map(params p, std::optional<int32> radius = std::nullopt);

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
    friend class region_registry;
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
    static constexpr vec2i empty_cell{cell_reach + 1, cell_reach + 1};

    explicit region_registry(std::optional<int32> region_radius);
    region_registry(std::optional<int32> region_radius, const region_map& map);

    [[nodiscard]] static auto id_of(vec2i cell) -> ::vw::content::region_id;
    [[nodiscard]] static auto cell_of(::vw::content::region_id id) -> std::optional<vec2i>;

    [[nodiscard]] auto kind_of(vec2i cell) const -> region_kind;
    [[nodiscard]] auto describe(::vw::content::region_id id) const -> region_desc;

private:
    std::optional<int32> region_radius_;
    std::shared_ptr<const region_map::growth_grid> growth_;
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

    auto prepare_raster(::vw::content::tile_coord first, ::vw::content::tile_coord last) const
        -> void;
    [[nodiscard]] auto extent_voxels() const -> int32;
    [[nodiscard]] auto cell_info(region_address address) const -> const region_cell*;
    [[nodiscard]] auto cells() const -> std::span<const region_cell>;
    [[nodiscard]] auto regions() const -> std::span<const region_info>;
    [[nodiscard]] auto cell_info(::vw::content::region_id id) const -> const region_cell*;
    [[nodiscard]] auto info(::vw::content::region_id id) const -> const region_info*;
    [[nodiscard]] auto primary_at(int32 wx, int32 wz) const -> ::vw::content::region_id;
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

namespace vw::game {

struct region_window {
    vec2i first;
    vec2i last;
};

struct region_partition {
    vec2i centre{};
    int32 half   = 0;
    int32 extent = 0;
    std::vector<::vw::content::region_id> raster;
    std::vector<region_cell> cells;
    std::vector<region_info> regions;
    std::vector<uint16> cell_index;
    std::vector<uint16> region_index;

    [[nodiscard]] auto primary(vec2i pixel) const -> ::vw::content::region_id;
    [[nodiscard]] auto owner(vec2i pixel) const -> ::vw::content::region_id;
    [[nodiscard]] auto cell_info(::vw::content::region_id id) const -> const region_cell*;
    [[nodiscard]] auto info(::vw::content::region_id id) const -> const region_info*;
};

[[nodiscard]] auto build_region_partition(
    const region_map::params& params,
    std::optional<int32> radius,
    std::optional<region_window> window = std::nullopt
) -> region_partition;

}  // namespace vw::game
