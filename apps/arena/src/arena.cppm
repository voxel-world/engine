export module vw.arena;

import std;

import vw.core;
import vw.gfx.window;
import vw.world.content;
import vw.world;
import vw.game.worldgen;
import vw.game;
import vw.game.client;
import vw.gfx;

export namespace vw::arena {

class training_ground final {
public:
    training_ground(ecs::world& world, vec2i centre);

    auto build_some() -> void;

    [[nodiscard]] auto is_built() const -> bool;
    [[nodiscard]] auto built_share() const -> float32;
    [[nodiscard]] auto player_post() const -> vec2f;
    [[nodiscard]] auto skeleton_posts() const -> std::span<const vec2f>;
    [[nodiscard]] auto ally_posts() const -> std::span<const vec2f>;
    [[nodiscard]] auto torch_posts() const -> std::span<const vec2f>;
    [[nodiscard]] auto is_archer_post(std::size_t index) const -> bool;
    [[nodiscard]] static auto torch_offsets() -> std::span<const vec2i>;

private:
    struct fill {
        vec3i low;
        vec3i high;
        voxel with;
        bool only_empty = false;
    };

    auto plan_(int32 floor_y) -> void;
    auto plan_light_corner_(int32 floor_y) -> void;
    auto plan_static_lights_(int32 floor_y) -> void;
    [[nodiscard]] auto columns_loaded_(const ecs::world_grid& grid) const -> bool;
    [[nodiscard]] auto post_of_(int32 x, int32 z) const -> vec2f;

    ecs::world* world_;
    vec2i centre_;
    std::vector<fill> fills_;
    std::vector<vec2f> skeleton_posts_;
    std::vector<vec2f> ally_posts_;
    std::vector<vec2f> torch_posts_;
    std::size_t next_fill_ = 0;
    int32 frames_waited_   = 0;
    bool planned_          = false;
};

}  // namespace vw::arena

export namespace vw::arena {

struct world_setup_result {
    game::perlin_terrain_generator::params generator_params;
};

inline constexpr std::string_view torch_fixture = "arena.torch";
inline constexpr std::string_view chest_fixture = "arena.chest";
inline constexpr std::string_view altar_fixture = "arena.altar";

struct arena_fixture_spot final {
    std::string_view kind{};
    vec2i offset{};
};

// см. docs/architecture/world.md#хранилище-мира
class arena_decorator final : public ecs::tile_decorator {
public:
    arena_decorator(game::perlin_terrain_generator::params params, vec2i centre);

    auto decorate(::vw::content::tile_coord tile, std::span<ecs::terrain_column_draft> columns)
        -> void override;

    [[nodiscard]] static auto spots() -> std::span<const arena_fixture_spot>;

private:
    [[nodiscard]] auto floor_y_() -> std::optional<int32>;

    game::perlin_terrain_generator generator_;
    vec2i centre_;
    int32 units_ = ecs::default_world_units_per_voxel;
    std::once_flag floor_once_;
    std::optional<int32> floor_;
};

auto setup_world_grid(ecs::world& world, task_executor& executor) -> world_setup_result;

}  // namespace vw::arena

export namespace vw::arena {

struct shot_pose final {
    vec2f from_post_voxels{0.0F, 0.0F};
    float32 above_ground_voxels = 12.0F;
    float32 pitch_degrees       = -10.0F;
    float32 yaw_degrees         = 0.0F;
    float32 time_of_day         = 0.5F;
};

struct arena_shot final {
    std::filesystem::path path;
    shot_pose pose;
    int32 settle_frames = 240;
};

[[nodiscard]] auto shot_pose_names() -> std::span<const std::string_view>;
[[nodiscard]] auto find_shot_pose(std::string_view wanted) -> std::optional<shot_pose>;

}  // namespace vw::arena

export namespace vw::arena {

struct debug_key final {
    plat::keyboard::keys key;
    std::string_view name;
    std::string_view label;
    std::function<void()> act;
    std::function<bool()> state;
};

class arena_app final : public gfx::app {
public:
    arena_app(
        gfx::engine& eng, task_executor& executor, std::optional<arena_shot> shot = std::nullopt
    );
    ~arena_app() override = default;

    auto update(float32 delta_time) -> void override;
    auto render(float delta_time) -> void override;
    [[nodiscard]] auto model_memory_scene_ready() const -> bool;
    [[nodiscard]] auto model_memory_scene_started() const -> bool;

private:
    auto handle_key_press(plat::keyboard::keys key) -> void;
    auto load_assets() -> game::item_catalog;
    auto load_input_bindings_() -> void;
    auto forward_input_() -> void;
    auto set_mouse_captured_(bool captured) -> void;
    auto staff_ground_() -> void;
    auto send_to_posts_() -> void;
    auto spawn_allies_() -> void;
    auto revive_allies_() -> void;
    auto load_interface_() -> void;
    auto draw_interface_() -> void;
    auto load_words_() -> void;
    auto open_screen_(std::unique_ptr<client::screen> shown, bool alone = false) -> void;
    auto close_screens_() -> void;
    auto screens_changed_(bool was_open) -> void;
    auto draw_screens_() -> void;
    auto start_ground_() -> void;
    auto throw_debug_thing_() -> void;
    auto reset_ground_() -> void;
    auto revive_everyone_() -> void;
    auto toggle_brains_() -> void;
    auto place_props_() -> void;
    auto place_chest_() -> void;
    auto register_fixture_kinds_() -> void;
    [[nodiscard]] auto make_node_(std::string_view prefab, std::string_view name) -> ecs::entity;
    auto seat_fixture_(ecs::entity made) -> void;
    auto show_interface_() -> void;
    auto aim_shot_() -> void;
    auto tick_shot_() -> void;

    task_executor* executor_;
    vw::content::vox_parser_plain parser_;
    vw::content::model_library model_library_;
    vw::content::asset_storage assets_;

    gfx::day_night_cycle day_night_;

    std::optional<client::local_player> session_;
    std::optional<training_ground> ground_;
    std::vector<ecs::entity> skeletons_;
    std::vector<ecs::entity> allies_;

    game::perlin_terrain_generator::params generator_params_;
    bool skeletons_think_ = false;
    bool ground_staffed_  = false;
    int32 staffing_wait_  = 0;
    bool show_colliders_  = false;
    bool mouse_captured_  = false;
    gfx::sprite_sheet ui_sheet_;
    std::optional<ui::atlas> ui_atlas_;
    ui::canvas ui_canvas_;
    std::vector<gfx::sprite_quad> ui_quads_;
    std::vector<client::showcase_shape> ui_shapes_;
    std::vector<client::showcase_piece> ui_pieces_;
    float32 ui_spin_degrees_ = 0.0f;
    std::vector<client::creature_mark> ui_marks_;
    client::hud_memory ui_memory_;
    vec2f ui_pointer_{0.0f, 0.0f};
    bool ui_pointer_moved_ = false;
    bool ui_pointer_held_  = false;
    bool ui_alt_click_     = false;
    int32 ui_step_         = 0;
    bool ui_accept_        = false;
    client::screen_stack screens_;
    std::vector<debug_key> debug_keys_;
    std::vector<client::debug_shape> debug_shapes_;
    client::screen_hooks screen_hooks_;
    bool captured_before_screens_ = false;
    bool was_dead_                = false;
    bool started_                 = false;
    float32 frame_seconds_        = 0.0f;
    uint32 drops_thrown_          = 0;
    float32 ui_wheel_             = 0.0f;
    ecs::tick_event_cursor chest_cursor_;
    ecs::entity chest_;
    ecs::entity chest_lid_;
    std::vector<ecs::entity> unseated_fixtures_;
    bool props_placed_ = false;
    std::optional<arena_shot> shot_;
    int32 shot_frames_   = 0;
    bool shot_requested_ = false;
    std::unique_ptr<ui::font> ui_font_;
    std::optional<ui::glyph_sheet> ui_glyphs_;
    gfx::sprite_sheet ui_glyph_sheet_;
    uint64 ui_glyphs_shown_ = 0;
    ui::text_table ui_words_;
    client::hud_keys ui_keys_;
    bool ui_in_russian_ = true;
};

}  // namespace vw::arena

export namespace vw::arena {

struct model_memory_probe_result final {
    bool completed = false;
    bool success   = false;
};

class model_memory_probe_app final : public gfx::app {
public:
    model_memory_probe_app(
        gfx::engine& eng,
        task_executor& executor,
        std::filesystem::path report_path,
        model_memory_probe_result& result
    );
    ~model_memory_probe_app() override;
    auto update(float32 delta_time) -> void override;
    auto render(float32 delta_time) -> void override;

private:
    struct state;
    task_executor* executor_;
    arena_app arena_;
    std::unique_ptr<state> state_;
};

}  // namespace vw::arena

export namespace vw::arena {

auto register_debug_panels(
    gfx::engine& engine,
    ecs::entity player,
    client::third_person_camera_controller& camera_controller,
    gfx::day_night_cycle& day_night
) -> void;

auto render_debug_hud(
    const gfx::engine& engine,
    std::span<const debug_key> keys,
    bool mouse_captured,
    float32 ground_built_share
) -> void;

}  // namespace vw::arena
