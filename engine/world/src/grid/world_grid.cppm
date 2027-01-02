export module vw.world:grid.world_grid;
import :grid.coord_map;
import :grid.visibility;
import :grid.chunk;
import :grid.chunk_storage;
import :grid.cell;
import :grid.world_edit_stream;
import :simulation.cell_step;
import :grid.placement;
import :generation.tile_builder;

import std;

import vw.core;
import vw.world.content;
import :ecs;

namespace vw::ecs {

struct motion_region {
    uint32 count = 0;
    bool dirty   = false;
    bool settled = false;
    bool rebuild = false;
    std::vector<vec3i> surface;
    std::shared_ptr<::vw::content::model_draft> draft;
};

}  // namespace vw::ecs

export namespace vw::ecs {

struct moving_cell {
    cell_move move;
    uint64 tick;
    uint64 id;
    vec3i origin;
    uint64 next_tick;
};

struct occupancy_change {
    vec3i chunk{};
    vec3i position{};
    bool whole_chunk  = true;
    bool whole_column = false;

    auto operator==(const occupancy_change&) const -> bool = default;
};

enum class world_chunk_kind : uint8 { unknown, air, stone, data };

struct world_chunk_read {
    world_chunk_kind kind = world_chunk_kind::unknown;
    const chunk* held     = nullptr;
    ::vw::content::model_view voxels;

    [[nodiscard]] auto is_solid() const -> bool {
        return held != nullptr ? held->is_solid() : kind == world_chunk_kind::stone;
    }
};

struct world_edit_storage;
class world_grid;

enum class world_edit_error : uint8 {
    closed,
    busy,
    invalid_region,
    unknown_column,
    missing_terrain,
    occupied,
    stale,
    model_failure,
    invalid_cover,
    no_support,
    invalid_fixture,
    outside_world,
};

struct world_edit_result {
    uint32 voxels      = 0;
    uint32 states      = 0;
    uint32 chunks      = 0;
    uint32 cover_cells = 0;
    uint32 fixtures    = 0;
};

class world_edit_transaction {
public:
    world_edit_transaction() = default;
    ~world_edit_transaction();
    world_edit_transaction(const world_edit_transaction&)                    = delete;
    auto operator=(const world_edit_transaction&) -> world_edit_transaction& = delete;
    world_edit_transaction(world_edit_transaction&& other) noexcept;
    auto operator=(world_edit_transaction&& other) noexcept -> world_edit_transaction&;
    auto set_voxel(vec3i cell, voxel value) -> std::expected<void, world_edit_error>;
    auto fill_voxels(vec3i low, vec3i high, voxel value, bool only_empty = false)
        -> std::expected<uint32, world_edit_error>;
    auto set_state(vec3i cell, voxel_state state) -> std::expected<void, world_edit_error>;
    auto carve(vec3i low, vec3i high) -> std::expected<uint32, world_edit_error>;
    auto set_cover(vec3i occupied_cell, uint8 form) -> std::expected<void, world_edit_error>;
    auto cover_at(vec3i occupied_cell) -> std::expected<uint8, world_edit_error>;
    auto read_matter(vec3i cell) -> std::expected<voxel, world_edit_error>;
    auto seat_fixture(entity owner, const physics::cell_box& footprint)
        -> std::expected<void, world_edit_error>;
    auto move_fixture(entity owner, const transform& pose, const physics::cell_box& footprint)
        -> std::expected<void, world_edit_error>;
    auto unseat_fixture(entity owner) -> std::expected<void, world_edit_error>;
    auto fixture_at(vec3i cell) -> std::expected<entity, world_edit_error>;
    auto commit() -> std::expected<world_edit_result, world_edit_error>;
    auto abort() -> void;

private:
    friend class world_grid;
    friend class cell_schedule;
    friend struct world_edit_storage;
    explicit world_edit_transaction(world_grid& grid);
    auto stage_moves_(std::span<const cell_move> moves) -> std::expected<void, world_edit_error>;
    world_grid* grid_ = nullptr;
};

enum class cover_import_reason : uint8 {
    invalid_support,
    invalid_form,
    unknown_column,
    missing_support,
    terrain,
    fixture,
    duplicate
};

struct cover_import_report {
    vec3i source_chunk;
    vec3i support;
    uint8 form                 = 0;
    cover_import_reason reason = cover_import_reason::invalid_support;
};

class world_grid {
public:
    explicit world_grid(world& w, int32 world_units_per_voxel = default_world_units_per_voxel);
    ~world_grid();

    world_grid(const world_grid&)                    = delete;
    auto operator=(const world_grid&) -> world_grid& = delete;
    world_grid(world_grid&&)                         = delete;
    auto operator=(world_grid&&) -> world_grid&      = delete;

    [[nodiscard]] auto get_color(vec3i world_pos) const -> color_id;
    [[nodiscard]] auto get_voxel(vec3i world_pos) const -> voxel;
    auto set_voxel(vec3i world_pos, voxel v) -> void;
    [[nodiscard]] auto begin_edit() -> std::expected<world_edit_transaction, world_edit_error>;

    // см. docs/architecture/world.md#мировая-сетка
    auto fill_voxels(vec3i low, vec3i high, voxel v, bool only_empty = false) -> uint32;

    [[nodiscard]] auto get_state(vec3i world_pos) const -> voxel_state;
    auto set_state(vec3i world_pos, voxel_state state) -> void;

    [[nodiscard]] auto cell_of(const vec3f& world_pos) const -> vec3i;
    [[nodiscard]] auto cell_at(vec3i at) const -> std::optional<cell>;
    [[nodiscard]] auto read_cover(
        vec3i support_chunk
    ) const -> cover_read_view {
        return placements_.read_cover(support_chunk);
    }
    [[nodiscard]] auto cover_at(
        vec3i occupied_cell
    ) const -> uint8 {
        return placements_.cover_at(occupied_cell);
    }
    [[nodiscard]] auto export_cover_payload(vec3i support_chunk) const
        -> ::vw::content::cover_layer;
    [[nodiscard]] auto cover_import_reports() const -> std::span<const cover_import_report> {
        return cover_import_reports_;
    }
    auto clear_cover_import_reports() -> void {
        cover_import_reports_.clear();
    }
    auto plant_cover(vec3i at, uint8 form) -> std::expected<void, std::string>;
    auto clear_cell(vec3i at) -> void;
    auto wake_cells(vec3i low, vec3i high) -> void;
    auto wake_cells(vec3f center, float32 radius) -> void;
    [[nodiscard]] auto moving_cells() const -> std::span<const moving_cell> {
        return moving_;
    }

    // см. docs/architecture/world.md#мировая-сетка
    auto seat_fixture(entity owner) -> bool;
    auto seat_fixture(entity owner, const physics::cell_box& footprint)
        -> std::expected<void, placement_error>;
    auto unseat_fixture(entity owner) -> void;
    [[nodiscard]] inline auto fixture_at(
        vec3i at
    ) const -> entity {
        return placements_.at(at);
    }
    [[nodiscard]] inline auto fixture_probe(
        vec3i at
    ) const -> placement_probe {
        return placements_.probe(at);
    }
    [[nodiscard]] auto get_fixtures() const -> std::span<const fixture_entry> {
        return fixtures_;
    }
    [[nodiscard]] auto placement_conflicts() const -> std::span<const placement_conflict> {
        return placement_conflicts_;
    }
    auto clear_placement_conflicts() -> void {
        placement_conflicts_.clear();
    }
    [[nodiscard]] auto take_broken_fixtures() -> std::vector<entity>;

    // см. docs/architecture/world.md#мировая-сетка
    auto carve(vec3i low, vec3i high) -> uint32;

    [[nodiscard]] auto has_chunk(vec3i chunk_coord) const -> bool;
    [[nodiscard]] auto get_chunk(vec3i chunk_coord) -> chunk*;
    [[nodiscard]] auto find_chunk(vec3i chunk_coord) const -> const chunk*;

    [[nodiscard]] auto get_surface_voxel_y(int32 voxel_x, int32 voxel_z) const
        -> std::optional<int32>;
    [[nodiscard]] auto has_column(vec2i coord) const -> bool;
    [[nodiscard]] auto chunk_kind(vec3i chunk_coord) const -> world_chunk_kind;
    [[nodiscard]] auto chunk_known(
        vec3i chunk_coord
    ) const -> bool {
        return chunk_kind(chunk_coord) != world_chunk_kind::unknown;
    }
    [[nodiscard]] auto absent_voxel(vec3i chunk_coord) const -> voxel;
    [[nodiscard]] auto matter_at(vec3i cell) const -> voxel;
    // см. docs/architecture/world.md#вид-чанка
    auto bare_stone(vec3i chunk_coord) -> chunk*;
    auto bare_stone_around(vec3i chunk_coord, uint8 faces) -> void;
    [[nodiscard]] auto take_bared() -> std::vector<vec3i>;
    // см. docs/architecture/world.md#резидентность
    [[nodiscard]] auto absent_sky(vec3i chunk_coord) const -> uint8;
    // см. docs/architecture/world.md#свет-мира
    [[nodiscard]] auto sky_of(vec3i chunk_coord) const -> const ::vw::content::light_field*;
    auto set_air_sky(vec3i chunk_coord, ::vw::content::light_field field) -> void;
    [[nodiscard]] auto edit_air_sky(vec3i chunk_coord) -> ::vw::content::light_field*;
    auto take_air_sky(vec3i chunk_coord) -> std::optional<::vw::content::light_field>;
    [[nodiscard]] auto tops_of(vec2i column) const -> ::vw::content::top_map_ptr;
    [[nodiscard]] auto edit_tops(vec2i column) -> ::vw::content::top_map*;
    auto set_tops(vec2i column, ::vw::content::top_map_ptr tops) -> void;
    auto drop_tops(vec2i column) -> void;
    [[nodiscard]] auto column_record_of(vec2i column) const -> const ::vw::content::column_record*;

    template <typename F>
    auto for_each_air_sky(
        F&& f
    ) const -> void {
        for (const auto& [coord, field] : air_sky_) {
            f(coord, field);
        }
    }

    template <typename F>
    auto for_each_tops(
        F&& f
    ) const -> void {
        for (const auto& [column, tops] : tops_) {
            f(column, *tops);
        }
    }

    auto forget_record(vec3i chunk_coord) -> bool;
    [[nodiscard]] auto has_tile(::vw::content::tile_coord tile) const -> bool;
    auto set_tile_directory(
        ::vw::content::tile_coord tile, const ::vw::content::tile_directory& directory
    ) -> void;
    auto forget_tile(::vw::content::tile_coord tile) -> void;

    [[nodiscard]] auto column_levels(vec2i coord) const -> std::span<const int32>;
    [[nodiscard]] auto column_count() const -> uint32;
    [[nodiscard]] auto chunk_count() const -> uint32;

    [[nodiscard]] auto drawn_chunk_count() const -> uint32;

    auto place_chunk(
        vec3i chunk_coord,
        std::shared_ptr<::vw::content::chunk_volume> volume,
        ::vw::content::model_owner owner = {}
    ) -> chunk*;
    auto register_column(vec2i coord, std::vector<int32> y_levels) -> void;
    auto ensure_chunk(vec3i chunk_coord) -> chunk*;
    auto unload_column(vec2i coord) -> void;
    auto unload_chunk(vec3i chunk_coord) -> std::unique_ptr<chunk>;

    auto refresh_chunk(vec3i chunk_coord) -> void;

    [[nodiscard]] auto occupancy_serial() const -> uint64;
    [[nodiscard]] auto edit_serial() const -> uint64 {
        return edits_.serial();
    }
    [[nodiscard]] auto edits_since(
        uint64 serial
    ) const -> std::optional<std::span<const world_edit_batch>> {
        return edits_.since(serial);
    }
    [[nodiscard]] inline auto topology_revision() const -> uint64 {
        return topology_revision_;
    }
    [[nodiscard]] auto occupancy_changes_since(uint64 serial) const
        -> std::optional<std::span<const occupancy_change>>;

    [[nodiscard]] auto world_units_per_voxel() const -> int32;

    template <typename F>
    auto for_each_chunk(
        F&& f
    ) const -> void {
        chunks_.for_each(std::forward<F>(f));
    }

    [[nodiscard]] auto world_to_chunk_coord(vec3i world_pos) const -> vec3i;
    [[nodiscard]] auto world_to_local_coord(vec3i world_pos) const -> vec3i;
    [[nodiscard]] auto chunk_to_world_coord(vec3i chunk_coord) const -> vec3i;

private:
    friend class world_edit_transaction;
    friend struct world_edit_storage;
    friend class cell_simulation_system;
    friend class world_grid_system;
    friend class cell_schedule;
    auto publish_edits_(world_edit_batch& batch) -> void;
    auto note_fixture_edit_(const fixture_entry& entry, bool added) -> void;
    auto restore_cells_(vec3i coord) -> void;
    auto update_motion_(world_edit_batch& batch) -> void;
    auto erase_motion_(uint32 slot) -> void;
    auto settle_motion_(vec3i at, world_edit_batch& batch) -> void;
    auto forget_motion_(vec3i coord) -> void;
    auto begin_edit_(bool skip_absent) -> std::expected<world_edit_transaction, world_edit_error>;
    auto set_cover_(vec3i support, uint8 form) -> void;
    auto stage_cover_payload_(vec3i source_chunk, const ::vw::content::cover_layer& payload)
        -> void;
    auto flush_cover_payloads_(vec2i column) -> void;
    auto import_cover_payload_(vec3i source_chunk, const ::vw::content::cover_layer& payload)
        -> void;
    auto reconcile_buried_cover_(vec3i terrain_chunk) -> void;
    auto clear_pending_cover_(vec2i column) -> void;
    auto insert_chunk_(
        vec3i chunk_coord,
        std::shared_ptr<::vw::content::chunk_volume> volume,
        ::vw::content::model_owner owner
    ) -> chunk*;
    auto bare_stone_beside_air_(vec2i column) -> void;
    auto renew_seam_(vec3i chunk_coord, spatial::cube::face face) -> void;
    auto redraw_chunk_(vec3i chunk_coord) -> void;
    auto note_occupancy_change_(const occupancy_change& change) -> void;
    auto seat_fixture_(entity owner, std::optional<physics::cell_box> footprint, bool replace_cover)
        -> std::expected<void, placement_error>;
    auto prepare_fixture_(
        entity owner, std::optional<physics::cell_box> footprint, const transform& pose
    ) const -> std::expected<fixture_entry, placement_error>;
    auto publish_fixture_(fixture_entry&& entry) -> void;
    [[nodiscard]] auto fixture_host_(entity owner) const -> world_grid*;
    [[nodiscard]] auto fixture_(entity owner) -> fixture_entry*;
    [[nodiscard]] auto fixture_(entity owner) const -> const fixture_entry*;
    auto take_fixture_(entity owner) -> std::optional<fixture_entry>;
    auto release_fixture_bodies_(fixture_entry& entry) -> void;
    auto clear_fixtures_() -> void;
    auto unload_fixture_chunk_(vec3i coord) -> void;
    auto reconcile_fixture_chunk_(vec3i coord) -> void;
    auto reconcile_fixture_support_(vec3i coord) -> void;
    auto reconcile_fixture_column_(vec2i coord) -> void;
    auto note_column_known_(vec2i coord) -> void;
    auto clear_cover_at_(vec3i occupied_cell) -> void;
    auto collect_carved_fixtures_(vec3i low, vec3i high, std::vector<entity>& owners) const -> void;
    auto check_support_near_(std::span<const vec3i> chunk_coords) -> void;
    auto break_fixture_(entity owner) -> void;
    auto note_fixture_chunks_(const fixture_entry& entry, vec3i chunk_coord) -> void;

    placement_index placements_;
    coord_map<vec3i, ::vw::content::cover_layer> pending_cover_;
    coord_map<vec2i, std::vector<int32>> pending_cover_columns_;
    std::vector<cover_entry> cover_import_scratch_;
    std::vector<cover_import_report> cover_import_reports_;
    std::vector<fixture_entry> fixtures_;
    std::vector<uint32> fixture_slots_;
    coord_map<vec3i, std::vector<entity>> fixture_chunks_;
    mutable std::vector<entity> fixture_query_scratch_;
    std::vector<placement_conflict> placement_conflicts_;
    std::vector<vec3i> placement_cover_scratch_;
    std::vector<entity> broken_fixtures_;

    world* world_;
    int32 world_units_per_voxel_{1};
    chunk_storage chunks_;
    coord_map<vec2i, std::vector<int32>> column_chunks_;
    coord_map<vec2i, ::vw::content::column_record> known_columns_;
    std::unordered_map<vec2i, std::shared_ptr<::vw::content::top_map>> tops_;
    std::unordered_map<vec3i, ::vw::content::light_field> air_sky_;
    std::vector<vec3i> bared_;
    uint32 drawn_chunks_ = 0;

    uint64 occupancy_first_serial_;
    uint64 topology_revision_ = 1;
    std::vector<occupancy_change> occupancy_log_;
    world_edit_stream edits_;
    cell_schedule cells_;
    std::vector<moving_cell> moving_;
    coord_map<vec3i, uint32> moving_slots_;
    coord_map<vec3i, motion_region> motion_regions_;
    uint64 next_motion_           = 1;
    world_edit_batch* publishing_ = nullptr;
    std::unique_ptr<world_edit_storage> edit_storage_;
};

class world_read_context {
public:
    explicit world_read_context(
        const world_grid& grid
    )
        : grid_{&grid} {}

    [[nodiscard]] inline auto find_chunk(
        vec3i coord
    ) const -> const chunk* {
        refresh_();
        if (!held_known_ || coord != held_coord_) {
            held_       = grid_->find_chunk(coord);
            held_coord_ = coord;
            held_known_ = true;
        }
        return held_;
    }

    [[nodiscard]] inline auto read(
        vec3i coord
    ) const -> world_chunk_read {
        if (const chunk* held = find_chunk(coord); held != nullptr) {
            return {
                .kind   = world_chunk_kind::data,
                .held   = held,
                .voxels = held->get_volume()->read_voxels()
            };
        }
        return {.kind = kind_of(coord)};
    }

    [[nodiscard]] inline auto chunk_known(
        vec3i coord
    ) const -> bool {
        return kind_of(coord) != world_chunk_kind::unknown;
    }

    [[nodiscard]] inline auto kind_of(
        vec3i coord
    ) const -> world_chunk_kind {
        if (find_chunk(coord) != nullptr) {
            return world_chunk_kind::data;
        }
        if (!kind_known_ || coord != kind_coord_) {
            kind_coord_ = coord;
            kind_       = grid_->chunk_kind(coord);
            kind_known_ = true;
        }
        return kind_;
    }

    [[nodiscard]] inline auto matter_at(
        vec3i cell
    ) const -> voxel {
        const vec3i coord{cell.x >> 6, cell.y >> 6, cell.z >> 6};
        if (const chunk* held = find_chunk(coord); held != nullptr) {
            return held->get_voxel({cell.x & 63, cell.y & 63, cell.z & 63});
        }
        return kind_of(coord) == world_chunk_kind::stone ? grid_->absent_voxel(coord) : voxel{};
    }

    [[nodiscard]] inline auto has_column(
        vec2i coord
    ) const -> bool {
        refresh_();
        if (!column_known_ || coord != column_coord_) {
            column_coord_  = coord;
            column_loaded_ = grid_->has_column(coord);
            column_known_  = true;
        }
        return column_loaded_;
    }

private:
    inline auto refresh_() const -> void {
        const uint64 revision = grid_->topology_revision();
        if (revision != topology_revision_) {
            held_              = nullptr;
            held_known_        = false;
            column_known_      = false;
            kind_known_        = false;
            topology_revision_ = revision;
        }
    }

    const world_grid* grid_;
    mutable uint64 topology_revision_ = 0;
    mutable const chunk* held_        = nullptr;
    mutable vec3i held_coord_{};
    mutable bool held_known_ = false;
    mutable vec2i column_coord_{};
    mutable bool column_loaded_ = false;
    mutable bool column_known_  = false;
    mutable vec3i kind_coord_{};
    mutable world_chunk_kind kind_ = world_chunk_kind::unknown;
    mutable bool kind_known_       = false;
};
}  // namespace vw::ecs
