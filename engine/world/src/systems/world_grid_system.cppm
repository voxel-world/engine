export module vw.world:systems.world_grid;

import std;

import vw.core;
import vw.world.content;
import :ecs;
import :systems.scheduler;
import :components;
import :grid;
import :spatial;
import :generation;
import :light;
import :storage;
import :residency.shells;
import :residency.column_streamer;

export namespace vw::ecs {

class world;

struct world_grid_system_stats {
    float32 integrate_ms     = 0.0F;
    float32 stage_ms         = 0.0F;
    float32 boundary_from_ms = 0.0F;
    float32 chunk_create_ms  = 0.0F;
    float32 request_ms       = 0.0F;
    float32 plan_ms          = 0.0F;
    float32 unload_ms        = 0.0F;
    uint32 pending_count     = 0;
    uint32 loaded_count      = 0;
    uint32 drawn_count       = 0;
    uint32 staged_count      = 0;
    uint32 ready_count       = 0;
    uint32 tiles_known       = 0;
    uint32 tiles_pending     = 0;
    uint32 reads_pending     = 0;

    uint32 boundary_restored = 0;
    uint32 light_backlog     = 0;
    uint32 light_waiting     = 0;
    uint32 light_built       = 0;
    uint32 light_relit       = 0;
    float32 light_ms         = 0.0F;
};

struct residency_status {
    bool has_viewers       = false;
    bool near_ready        = false;
    bool visible_ready     = false;
    bool loading           = false;
    uint32 near_total      = 0;
    uint32 near_missing    = 0;
    uint32 visible_total   = 0;
    uint32 visible_missing = 0;
    uint32 tiles_pending   = 0;

    [[nodiscard]] auto progress() const -> float32 {
        return near_total == 0 ?
            1.0F :
            1.0F - (static_cast<float32>(near_missing) / static_cast<float32>(near_total));
    }
};

struct world_memory_stats {
    uint64 resident_chunks = 0;
    uint64 staged_chunks   = 0;
    uint64 known_columns   = 0;
    uint64 known_tiles     = 0;
    uint64 stored_tiles    = 0;
    uint64 light_bytes     = 0;
    uint64 stored_bytes    = 0;
};

class world_grid_system {
public:
    static constexpr std::string_view system_name = "world_grid";
    using observed_components = component_list<fixture_component, world_view_component>;

    explicit world_grid_system(world& w);
    ~world_grid_system();

    world_grid_system(const world_grid_system&)                    = delete;
    auto operator=(const world_grid_system&) -> world_grid_system& = delete;
    world_grid_system(world_grid_system&&) noexcept;
    auto operator=(world_grid_system&&) noexcept -> world_grid_system&;

    auto set_grid(std::unique_ptr<world_grid> grid) -> void;
    auto set_generator(std::unique_ptr<generation_queue> generator) -> void;
    auto set_saver(std::unique_ptr<checkpoint_writer> saver) -> void;
    [[nodiscard]] auto saver() -> checkpoint_writer*;
    [[nodiscard]] auto saver() const -> const checkpoint_writer*;
    auto save_all() -> void;

    [[nodiscard]] auto fixture_kinds() -> ::vw::ecs::fixture_kinds& {
        return fixture_kinds_;
    }
    [[nodiscard]] auto fixture_codecs() -> fixture_state_codecs& {
        return fixture_codecs_;
    }
    auto place_fixture(::vw::content::fixture_record record, vec3i cell)
        -> std::expected<entity, world_edit_error>;
    auto remove_fixture(entity owner) -> bool;
    [[nodiscard]] auto stored_fixture_records(vec3i chunk_coord) const
        -> std::vector<::vw::content::fixture_record>;
    [[nodiscard]] auto stored_fixture_count() const -> std::size_t;

    [[nodiscard]] auto grid() -> world_grid*;
    [[nodiscard]] auto grid() const -> const world_grid*;
    [[nodiscard]] auto generator() -> generation_queue*;
    [[nodiscard]] auto generator() const -> const generation_queue*;
    [[nodiscard]] auto reader() const -> const column_reader*;
    [[nodiscard]] auto has_grid() const -> bool;
    [[nodiscard]] auto has_generator() const -> bool;
    [[nodiscard]] auto planner() const -> const residency_planner& {
        return chunks_.planner;
    }
    [[nodiscard]] auto status() const -> const residency_status& {
        return status_;
    }
    [[nodiscard]] auto memory_stats() const -> world_memory_stats;
    [[nodiscard]] auto context_epoch() const -> uint64 {
        return context_epoch_;
    }

    auto request_boundary_refresh(std::span<const entity> entities) -> void;

    auto update(float32 dt) -> void;
    auto shutdown() -> void;

    template <typename C>
        requires std::same_as<C, fixture_component>
    auto on_add(entity e) -> void;

    template <typename C>
        requires std::same_as<C, fixture_component>
    auto on_remove(entity e) -> void;

    template <typename C>
        requires std::same_as<C, world_view_component>
    auto on_remove(entity e) -> void;

    [[nodiscard]] auto get_stats() const -> const world_grid_system_stats&;
    [[nodiscard]] auto get_generator_stats() const -> generation_stats;
    [[nodiscard]] auto get_reader_stats() const -> column_reader_stats;
    [[nodiscard]] auto get_light_stats() const -> sky_light_stats;
    [[nodiscard]] auto get_light_settings() -> light_settings& {
        return light_settings_;
    }
    [[nodiscard]] auto light_settled() const -> bool;
    [[nodiscard]] auto streaming_settled() const -> bool;

private:
    friend class world_grid;

    struct fixture_host_entry {
        entity owner     = invalid_entity;
        world_grid* host = nullptr;
    };

    [[nodiscard]] auto fixture_host_(entity owner) const -> world_grid*;
    auto bind_fixture_host_(entity owner, world_grid& host) -> void;
    auto unbind_fixture_host_(entity owner, const world_grid& host) -> void;

    enum class light_phase : uint8 { queued, building, stale };

    struct cell_span {
        int32 low  = std::numeric_limits<int32>::max();
        int32 high = std::numeric_limits<int32>::lowest();

        auto add(
            int32 from, int32 to
        ) -> void {
            low  = std::min({low, from, to});
            high = std::max({high, from, to});
        }

        [[nodiscard]] auto any() const -> bool {
            return low <= high;
        }
    };

    struct light_edit {
        vec3i coord{};
        std::span<const cell_delta> cells{};
        std::span<const vec3i> surface{};
        bool whole   = false;
        bool settled = false;
    };

    using light_rows = std::array<uint64, chunk::size>;

    // см. docs/architecture/world.md#резидентность
    struct chunk_layer {
        bool reseeded = false;
        bool replan   = false;

        std::unique_ptr<world_grid> grid;
        std::unique_ptr<generation_queue> generator;
        std::unique_ptr<column_reader> reader;
        residency_planner planner;

        std::vector<planned_tile> tile_plan;
        std::unordered_set<::vw::content::tile_coord> known_tiles;
        std::unordered_set<::vw::content::tile_coord> unknown_tiles;
        column_streamer columns;
        std::unordered_map<vec3i, chunk_data> staged;
        std::vector<vec3i> ready;
        bool ready_sorted = true;
        std::unordered_set<vec3i> queued;
        std::array<uint64, 4> status_revision{};
        bool settled = false;
        bool entered = false;
        std::vector<vec3i> arrivals;
        std::unordered_map<vec2i, ::vw::content::level_set> staged_levels;
        std::unordered_map<vec2i, ::vw::content::level_set> broken_levels;
        std::unordered_set<vec2i> touched;
        std::unique_ptr<sky_light_builder> light_builder;
        std::vector<vec3i> light_queue;
        std::unordered_map<vec3i, light_phase> light_phases;
        std::unordered_set<vec3i> light_blind;
        std::unordered_map<vec3i, ::vw::content::light_field> light_held;
        light_relight relight;
        bool light_sorted       = true;
        uint64 light_since      = 0;
        uint64 light_edit_since = 0;
        std::vector<uint8> light_projections;
        std::vector<light_edit> light_edits;
        std::vector<cell_span> light_spans;
        std::vector<chunk_data> retired_staged;
        std::vector<std::unique_ptr<chunk>> retired_chunks;
        std::vector<std::shared_ptr<::vw::content::chunk_volume>> retired_volumes;
    };

    auto restore_boundaries_() -> void;
    auto seat_fixtures_() -> void;
    auto refresh_viewers_() -> bool;
    auto plan_tiles_(chunk_layer& layer) -> void;
    auto dispatch_tiles_(chunk_layer& layer) -> void;
    auto accept_tiles_(chunk_layer& layer) -> void;
    auto dispatch_reads_(chunk_layer& layer) -> void;
    auto stage_arrivals_(chunk_layer& layer) -> void;
    auto integrate_ready_(chunk_layer& layer) -> void;
    auto adopt_bared_(chunk_layer& layer) -> void;
    auto unload_far_(chunk_layer& layer, const residency_planner& before) -> void;
    auto forget_far_tiles_(chunk_layer& layer) -> void;
    auto settle_retired_(chunk_layer& layer) -> void;
    auto update_status_(chunk_layer& layer) -> void;
    [[nodiscard]] auto unplaced_levels_(const chunk_layer& layer, vec2i column) const
        -> ::vw::content::level_set;
    [[nodiscard]] auto broken_levels_(const chunk_layer& layer, vec2i column) const
        -> ::vw::content::level_set;
    [[nodiscard]] auto is_unreadable_(const chunk_layer& layer, vec3i coord) const -> bool;
    [[nodiscard]] auto wanted_read_(chunk_layer& layer, vec2i column) -> column_request;
    auto stage_(chunk_layer& layer, vec3i coord, chunk_data data) -> void;
    auto note_unstaged_(chunk_layer& layer, vec3i coord) -> void;
    auto accept_tops_(chunk_layer& layer) -> void;
    auto queue_place_(chunk_layer& layer, vec3i coord) -> void;
    auto queue_light_(chunk_layer& layer, vec3i coord) -> void;
    auto find_ready_(chunk_layer& layer) -> void;
    auto build_light_(chunk_layer& layer) -> void;
    auto accept_light_(chunk_layer& layer) -> void;
    auto apply_light_(chunk_layer& layer, vec3i coord, ::vw::content::light_field field) -> void;
    auto relight_(chunk_layer& layer, vec3i low, vec3i high) -> void;
    [[nodiscard]] auto spread_edit_(chunk_layer& layer, vec3i low, vec3i high, int32 before_high)
        -> bool;
    auto run_relight_(chunk_layer& layer) -> void;
    [[nodiscard]] auto find_top_(const chunk_layer& layer, vec3i from) const
        -> std::pair<int32, bool>;
    auto settle_tops_(chunk_layer& layer, vec3i chunk_coord, const light_rows* rows = nullptr)
        -> cell_span;
    auto follow_sky_edits_(chunk_layer& layer, std::span<const light_edit> edits) -> void;
    auto fill_face_(
        chunk_layer& layer,
        ::vw::content::chunk_volume& vol,
        vec3i chunk_coord,
        spatial::cube::face face
    ) -> bool;
    auto refresh_boundary_(chunk_layer& layer, vec3i chunk_coord) -> bool;
    [[nodiscard]] auto model_at_(const chunk_layer& layer, vec3i chunk_coord) const
        -> ::vw::content::model_view;
    auto unload_chunk_(chunk_layer& layer, vec3i coord) -> void;
    auto wire_saver_() -> void;
    auto update_grid_stats_() -> void;
    auto follow_edits_(chunk_layer& layer) -> void;
    auto clear_transient_state_(chunk_layer& layer) -> void;
    auto spawn_fixtures_(vec3i chunk_coord, std::span<const ::vw::content::fixture_record> records)
        -> void;
    [[nodiscard]] auto spawn_fixture_(
        vec3i chunk_coord, const ::vw::content::fixture_record& record
    ) -> entity;
    auto drop_fixtures_(vec3i chunk_coord) -> void;
    auto drop_all_fixtures_() -> void;

    world* world_;
    std::vector<entity> boundary_requests_;
    std::size_t boundary_next_ = 0;
    uint64 context_epoch_      = 1;
    std::vector<fixture_host_entry> fixture_hosts_;
    chunk_layer chunks_;
    std::vector<residency_viewer> viewers_;
    light_settings light_settings_;
    residency_status status_;
    std::unique_ptr<checkpoint_writer> saver_;
    ::vw::ecs::fixture_kinds fixture_kinds_;
    fixture_state_codecs fixture_codecs_;
    std::unordered_map<vec3i, std::vector<entity>> stored_fixtures_;
    std::unordered_map<vec3i, std::vector<::vw::content::fixture_record>> orphan_fixtures_;

    world_grid_system_stats stats_;
};
}  // namespace vw::ecs
