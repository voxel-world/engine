export module vw.world:generation.levels;
import :generation.tile_builder;
import :generation.column;

import std;

import vw.core;
import vw.world.content;

export namespace vw::ecs {

// см. docs/architecture/world.md#генерация-мира
class world_layout {
public:
    virtual ~world_layout() = default;

    [[nodiscard]] virtual auto region_at(vec2i cell) const -> ::vw::content::region_id = 0;
    [[nodiscard]] virtual auto regions_near(::vw::content::tile_coord tile) const
        -> std::vector<::vw::content::region_id> = 0;
    [[nodiscard]] virtual auto raster_of(::vw::content::tile_coord tile) const
        -> ::vw::content::region_raster;
};

class region_planner {
public:
    virtual ~region_planner() = default;

    [[nodiscard]] virtual auto plan(::vw::content::region_id region) const
        -> ::vw::content::region_plan = 0;
};

class object_shape {
public:
    virtual ~object_shape() = default;

    [[nodiscard]] virtual auto touches(vec3i chunk) const -> bool = 0;
    virtual auto fill(terrain_chunk_draft& chunk) const -> void   = 0;
};

class object_builder {
public:
    virtual ~object_builder() = default;

    [[nodiscard]] virtual auto shape_of(const ::vw::content::placed_object& object) const
        -> std::shared_ptr<const object_shape> = 0;
};

class object_registry {
public:
    auto add(std::string kind, std::shared_ptr<const object_builder> builder) -> void;
    [[nodiscard]] auto shape_of(const ::vw::content::placed_object& object) const
        -> std::shared_ptr<const object_shape>;

private:
    std::unordered_map<std::string, std::shared_ptr<const object_builder>> builders_;
};

struct generation_levels {
    std::shared_ptr<const world_layout> layout{};
    std::shared_ptr<const region_planner> planner{};
    std::shared_ptr<const tile_builder> tiles{};
    object_registry objects{};

    generation_levels() = default;
    generation_levels(
        std::nullptr_t
    ) {}

    template <std::derived_from<tile_builder> Builder>
    generation_levels(
        std::unique_ptr<Builder> only
    )
        : tiles{std::move(only)} {}
};

struct planned_region {
    std::shared_ptr<const ::vw::content::region_plan> plan{};
    std::vector<std::shared_ptr<const object_shape>> shapes{};
};

using planned_regions = std::span<const std::shared_ptr<const planned_region>>;

[[nodiscard]] auto prepare_region(const object_registry& objects, ::vw::content::region_plan plan)
    -> std::shared_ptr<const planned_region>;
[[nodiscard]] auto regions_in(const ::vw::content::region_raster& raster)
    -> std::vector<::vw::content::region_id>;
[[nodiscard]] auto assemble_column(
    const tile_builder& tiles, planned_regions regions, vec2i coord, int32 world_units_per_voxel
) -> terrain_column_draft;

}  // namespace vw::ecs
