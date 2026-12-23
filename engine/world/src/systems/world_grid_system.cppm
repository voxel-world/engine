export module vw.world:systems.world_grid;

import std;

import vw.core;
import vw.world.content;
import :ecs;
import :systems.scheduler;
import :components;
import :grid;
import :spatial;
import :terrain;
import :light;
import :storage;

export namespace vw::ecs {

class world;

struct world_grid_system_stats {
    float32 integrate_ms       = 0.0F;
    float32 stage_ms           = 0.0F;
    float32 boundary_from_ms   = 0.0F;
    float32 chunk_create_ms    = 0.0F;
    float32 request_columns_ms = 0.0F;
    float32 rebuild_active_ms  = 0.0F;
    float32 unload_ms          = 0.0F;
    uint32 active_count        = 0;
    uint32 pending_count       = 0;
    uint32 loaded_count        = 0;

    uint32 drawn_count = 0;

    uint32 staged_count = 0;

    uint32 ready_count = 0;

    uint32 boundary_restored = 0;
    uint32 light_unlit       = 0;
    uint32 light_baking      = 0;
    uint32 light_backlog     = 0;
    uint32 light_relit       = 0;
    float32 light_ms         = 0.0F;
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
    auto set_loader(std::unique_ptr<chunk_loader> loader) -> void;
    auto set_saver(std::unique_ptr<chunk_saver> saver) -> void;
    [[nodiscard]] auto saver() -> chunk_saver*;
    [[nodiscard]] auto saver() const -> const chunk_saver*;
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
    [[nodiscard]] auto loader() -> chunk_loader*;
    [[nodiscard]] auto loader() const -> const chunk_loader*;
    [[nodiscard]] auto has_grid() const -> bool;
    [[nodiscard]] auto has_loader() const -> bool;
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
    [[nodiscard]] auto get_loader_stats() const -> column_gen_stats;
    [[nodiscard]] auto get_loader_task_stats() const -> task_group_stats;
    [[nodiscard]] auto get_light_settings() -> light_settings& {
        return light_settings_;
    }
    [[nodiscard]] auto get_light_latency() const -> std::pair<float32, float32>;
    [[nodiscard]] auto light_settled() const -> bool;

private:
    friend class world_grid;

    struct fixture_host_entry {
        entity owner     = invalid_entity;
        world_grid* host = nullptr;
    };

    [[nodiscard]] auto fixture_host_(entity owner) const -> world_grid*;
    auto bind_fixture_host_(entity owner, world_grid& host) -> void;
    auto unbind_fixture_host_(entity owner, const world_grid& host) -> void;

    static constexpr int32 apron_columns = 1;

    // см. docs/architecture/world.md#мировая-сетка
    struct column_square {
        vec2i middle{};
        int32 reach = -1;

        [[nodiscard]] auto contains(
            vec2i coord
        ) const -> bool {
            return reach >= 0 && std::abs(coord.x - middle.x) <= reach &&
                std::abs(coord.y - middle.y) <= reach;
        }

        [[nodiscard]] auto size() const -> uint32 {
            return reach < 0 ? 0U : static_cast<uint32>(((2 * reach) + 1) * ((2 * reach) + 1));
        }

        template <typename Each>
        auto for_each(
            Each&& each
        ) const -> void {
            for (int32 dx = -reach; dx <= reach; ++dx) {
                for (int32 dz = -reach; dz <= reach; ++dz) {
                    each(vec2i{middle.x + dx, middle.y + dz});
                }
            }
        }
    };

    struct column_layer {
        vec2i camera_column{};
        int32 draw_distance = 0;
        bool reseeded       = false;

        std::unique_ptr<world_grid> grid;
        std::unique_ptr<chunk_loader> loader;

        column_square active_columns;
        column_square pending_active_columns;
        std::vector<vec2i> pending_requests;
        std::unordered_map<vec2i, std::unique_ptr<gen_column>> staged_columns;
        std::vector<vec2i> ready_columns;
        std::optional<vec2i> integrating;
        std::optional<int32> faced_through;
        uint64 faced_since = 0;
        std::unique_ptr<light_baker> baker;
        std::unordered_set<vec2i> unlit_columns;
        std::vector<vec2i> lit_arrivals{};
        light_relight relight;
        uint64 light_since = 0;
        std::vector<vec2i> demotions;
        std::vector<std::unique_ptr<gen_column>> retired_columns;
        std::vector<std::shared_ptr<::vw::content::chunk_volume>> retired_volumes;
    };

    auto restore_boundaries_() -> void;
    auto seat_fixtures_() -> void;
    auto process_dirty_entity_(entity ent) -> bool;
    auto process_dirty_entities_() -> bool;
    auto stage_completed_columns_(column_layer& layer) -> void;
    auto integrate_completed_columns_(column_layer& layer) -> void;
    [[nodiscard]] auto next_column_to_integrate_(column_layer& layer) -> std::optional<vec2i>;
    auto refill_edited_sides_(column_layer& layer, gen_column& column) -> void;
    [[nodiscard]] auto column_available_(column_layer& layer, vec2i coord) const -> bool;
    [[nodiscard]] auto column_ready_(column_layer& layer, vec2i coord) const -> bool;
    [[nodiscard]] auto within_draw_(const column_layer& layer, vec2i coord) const -> bool;
    [[nodiscard]] auto column_top_(column_layer& layer, vec2i coord) -> std::optional<int32>;
    auto fill_face_(
        column_layer& layer,
        ::vw::content::chunk_volume& vol,
        vec3i chunk_coord,
        spatial::cube::face face
    ) -> bool;
    auto refresh_boundary_(column_layer& layer, vec3i chunk_coord) -> bool;
    auto run_layer_(column_layer& layer) -> void;
    [[nodiscard]] auto model_at_(column_layer& layer, vec3i chunk_coord) const
        -> ::vw::content::model_view;
    auto queue_if_ready_(column_layer& layer, vec2i coord) -> void;
    auto demote_column_(column_layer& layer, vec2i coord) -> void;
    auto wire_saver_() -> void;
    auto retire_column_(column_layer& layer, vec2i coord, bool drop_fixtures = true) -> void;
    auto settle_retired_(column_layer& layer) -> void;
    auto dispatch_column_requests_(column_layer& layer) -> void;
    auto update_grid_stats_() -> void;
    auto light_world_(column_layer& layer) -> void;
    auto follow_light_edits_(column_layer& layer) -> void;
    auto relight_every_column_(column_layer& layer) -> void;
    auto apply_light_bakes_(column_layer& layer) -> void;
    auto request_light_bakes_(column_layer& layer) -> void;
    [[nodiscard]] auto light_request_(column_layer& layer, vec2i coord) const
        -> std::optional<light_bake_request>;
    [[nodiscard]] auto volume_at_(column_layer& layer, vec3i chunk_coord) const
        -> const ::vw::content::chunk_volume*;
    [[nodiscard]] auto snapshot_at_(column_layer& layer, vec3i chunk_coord) const
        -> ::vw::content::model_snapshot;
    [[nodiscard]] auto levels_at_(column_layer& layer, vec2i coord) const -> std::vector<int32>;
    auto rebuild_active_set_() -> void;
    auto unload_inactive_columns_(column_layer& layer) -> void;
    auto rebuild_pending_requests_(column_layer& layer, vec2i camera_column) -> void;
    auto clear_grid_transient_state_(column_layer& layer) -> void;
    auto clear_loader_transient_state_(column_layer& layer) -> void;
    auto spawn_fixtures_(vec3i chunk_coord, std::span<const ::vw::content::fixture_record> records)
        -> void;
    [[nodiscard]] auto spawn_fixture_(
        vec3i chunk_coord, const ::vw::content::fixture_record& record
    ) -> entity;
    auto drop_fixtures_(vec2i column) -> void;
    auto drop_all_fixtures_() -> void;

    world* world_;
    std::vector<entity> boundary_requests_;
    std::size_t boundary_next_ = 0;
    uint64 context_epoch_      = 1;
    std::vector<fixture_host_entry> fixture_hosts_;
    column_layer columns_;
    std::unique_ptr<chunk_saver> saver_;
    ::vw::ecs::fixture_kinds fixture_kinds_;
    fixture_state_codecs fixture_codecs_;
    std::unordered_map<vec3i, std::vector<entity>> stored_fixtures_;
    std::unordered_map<vec3i, std::vector<::vw::content::fixture_record>> orphan_fixtures_;

    world_grid_system_stats stats_;
    light_settings light_settings_;
};
}  // namespace vw::ecs
