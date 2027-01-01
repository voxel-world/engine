module vw.arena;

import std;

import vw.core;
import vw.gfx.window;
import vw.world.content;
import vw.world;
import vw.game.worldgen;
import vw.game.world_options;
import vw.game;
import vw.game.client;
import vw.gfx;

namespace vw::arena {

namespace {

constexpr float32 day_length_seconds = 300.0f;
constexpr uint64 arena_seed          = 0x5EED0A2E4AULL;

auto standing_point(
    vec3i cell, int32 units_per_voxel
) -> vec3f {
    const auto unit = static_cast<float32>(units_per_voxel);
    return {
        (static_cast<float32>(cell.x) + 0.5f) * unit,
        static_cast<float32>(cell.y) * unit,
        (static_cast<float32>(cell.z) + 0.5f) * unit,
    };
}

auto check_dungeon(
    const ecs::world& world, ecs::entity player, const game::dungeon_layout& dungeon
) -> bool {
    const auto* grid = world.system<ecs::world_grid_system>().grid();
    const auto* box  = ecs::body_box_of(world, player);
    if (!grid || !box) {
        log::error("dungeon check requires a loaded grid and a player collider");
        return false;
    }
    const game::walker_shape walker{
        .half_width = box->size.x * 0.5f,
        .height     = box->size.y,
        .leg_voxels = world.get<ecs::walker_gait_component>(player).gait.leg_voxels,
    };
    if (dungeon.route.empty() || dungeon.route.front() != dungeon.entrance ||
        dungeon.route.back() != dungeon.heart) {
        log::error("dungeon route must connect the entrance and the heart");
        return false;
    }
    game::path_search search;
    std::vector<vec3f> stops;
    stops.reserve(dungeon.route.size() + 1);
    stops.push_back(world.get<ecs::transform_component>(player).get_position());
    for (const auto at : dungeon.route) {
        const vec3f point   = standing_point(at, grid->world_units_per_voxel());
        const auto standing = search.stand_near(*grid, walker, point);
        if (standing != point) {
            const int32 unit = grid->world_units_per_voxel();
            log::error(
                "dungeon route blocked at voxel ({}, {}, {}), ground {}, feet clear {}, "
                "nearby footing {}",
                at.x,
                at.y,
                at.z,
                !grid->get_voxel((at - vec3i{0, 1, 0}) * unit).is_empty(),
                grid->get_voxel(at * unit).is_empty(),
                standing.has_value()
            );
            return false;
        }
        stops.push_back(point);
    }
    std::vector<vec3f> path;
    for (const std::string_view direction : {"to heart", "back to spawn"}) {
        std::size_t steps = 0;
        for (std::size_t index = 1; index < stops.size(); ++index) {
            const vec3f from = stops[index - 1];
            const vec3f to   = stops[index];
            if (search.find(*grid, walker, from, to, path) != game::path_outcome::reached) {
                log::error(
                    "dungeon route {} failed at segment {}/{} after {} nodes, "
                    "from ({}, {}, {}) to ({}, {}, {})",
                    direction,
                    index,
                    stops.size() - 1,
                    search.get_last_expanded(),
                    from.x,
                    from.y,
                    from.z,
                    to.x,
                    to.y,
                    to.z
                );
                return false;
            }
            steps += path.size();
        }
        log::info(
            "dungeon route {} reached in {} steps across {} segments",
            direction,
            steps,
            stops.size() - 1
        );
        std::ranges::reverse(stops);
    }
    return true;
}

}  // namespace

arena_app::arena_app(
    gfx::engine& eng,
    task_executor& executor,
    std::optional<arena_shot> shot,
    const game::world_options& options,
    bool* dungeon_passed
)
    : app{eng}
    , executor_{&executor}
    , model_library_(
          eng.get_world().system<vw::ecs::model_system>().store(), eng.get_catalog(), "assets"
      )
    , assets_(parser_, model_library_)
    , dungeon_passed_{dungeon_passed}
    , shot_{std::move(shot)} {
    if (auto layers = ecs::layer_table::load("assets/data/layers.json")) {
        eng.get_world().resource<ecs::layer_table>() = std::move(*layers);
    } else {
        log::warn("the layer table is refused: {}", layers.error());
    }
    get_engine().get_debug_tool().set_visible(!(options.settings.prototype && shot_));
    load_interface_();
    if (auto loaded = day_night_.load_palette("assets/data/sky.json"); !loaded) {
        throw std::runtime_error(loaded.error());
    }
    day_night_.set_day_length_seconds(day_length_seconds);
    if (shot_) {
        day_night_.set_time_of_day(shot_->pose.time_of_day);
        day_night_.set_running(false);
        get_engine().get_renderer().get_wind_settings().speed = 0.0F;
    }
    day_night_.apply(get_engine().get_renderer());

    auto items = load_assets();

    auto& world  = get_engine().get_world();
    auto effects = client::vfx_catalog::load("assets/data/vfx.json", world.catalog());
    if (!effects) {
        log::warn("the effect catalog is refused: {}", effects.error());
    }
    auto classes = game::class_catalog::load("assets/data/classes.json");
    if (!classes) {
        log::warn("the class catalog is refused: {}", classes.error());
    }
    auto character = game::character_rules::load("assets/data/items.json");
    if (!character) {
        log::warn("the character rules are refused: {}", character.error());
    }
    auto loot = game::loot_catalog::load(
        "assets/data/loot.json", items, classes ? *classes : game::class_catalog{}
    );
    if (!loot) {
        log::warn("the loot rules are refused: {}", loot.error());
    }
    client::install_systems(
        world,
        assets_,
        std::move(items),
        effects ? std::move(*effects) : client::vfx_catalog{},
        loot ? std::move(*loot) : game::loot_catalog{},
        classes ? std::move(*classes) : game::class_catalog{},
        character.value_or(game::character_rules{})
    );
    world.system<game::dice_system>().set_seed(arena_seed);
    log::info("the arena rolls its dice from seed {:#x}", arena_seed);

    load_input_bindings_();
    if (options.settings.prototype) {
        auto& mapper = world.system<client::local_control_system>().mapper();
        mapper       = client::input_mapper{
            mapper.bindings(),
                  {.initial_look_yaw_degrees = 0.0F, .initial_look_pitch_degrees = -8.0F}
        };
    }
    forward_input_();
    set_mouse_captured_(true);
    screen_hooks_ = {
        .quit = [this] { get_engine().shutdown(); },
        .switch_language =
            [this] {
                ui_in_russian_ = !ui_in_russian_;
                load_words_();
                ui_keys_ = client::label_hud_keys(
                    get_engine()
                        .get_world()
                        .system<client::local_control_system>()
                        .mapper()
                        .bindings(),
                    ui_words_
                );
            },
    };
    open_screen_(std::make_unique<client::class_choice_screen>());
    debug_keys_ = {
        {plat::keyboard::keys::F1,
         "F1",
         "cursor",
         [this] { set_mouse_captured_(!mouse_captured_); },
         {}},
        {plat::keyboard::keys::F2,
         "F2",
         "boxes and paths",
         [this] { show_colliders_ = !show_colliders_; },
         [this] { return show_colliders_; }},
        {plat::keyboard::keys::F5,
         "F5",
         "throw a thing ahead, every third the debug loot",
         [this] { throw_debug_thing_(); },
         {}},
        {plat::keyboard::keys::F6,
         "F6",
         "everyone to posts, a fresh chest",
         [this] { reset_ground_(); },
         {}},
        {plat::keyboard::keys::F7, "F7", "revive all", [this] { revive_everyone_(); }, {}},
        {plat::keyboard::keys::F9,
         "F9",
         "brains",
         [this] { toggle_brains_(); },
         [this] { return skeletons_think_; }},
    };

    auto result       = setup_world_grid(world, *executor_, options);
    generator_params_ = std::move(result.generator_params);
    dungeon_          = std::move(result.dungeon);
    if (dungeon_) {
        const vec3i at   = dungeon_->entrance - vec3i{0, 0, 3};
        const vec3f post = standing_point(at, generator_params_.world_units_per_voxel);
        player_post_     = {post.x, post.z};
        log::info(
            "home dungeon spawn ({}, {}, {}), heart ({}, {}, {}), {} floors, {} rooms",
            at.x,
            at.y,
            at.z,
            dungeon_->heart.x,
            dungeon_->heart.y,
            dungeon_->heart.z,
            dungeon_->floors,
            dungeon_->rooms.size()
        );
        std::erase_if(debug_keys_, [](const debug_key& binding) {
            return binding.key == plat::keyboard::keys::F6 ||
                binding.key == plat::keyboard::keys::F9;
        });
    } else {
        register_fixture_kinds_();
        ground_.emplace(world, vec2i{0, 0});
        player_post_ = ground_->player_post();
    }

    session_.emplace(
        world,
        world.system<game::fighter_system>().spawn_at({}, player_post_, dungeon_ ? 1.0F : 0.0F),
        client::third_person_camera_params{
            .arm_length            = 80.0f,
            .arm_length_min        = 10.0f,
            .arm_length_max        = 200.0f,
            .target_offset         = {0.0f, 36.5f, 0.0f},
            .zoom_speed            = 5.0f,
            .collision_skin        = 3.0f,
            .pivot_rise            = 0.0f,
            .probe_radius          = 4.0f,
            .height_follow_seconds = 0.1f,
        }
    );
    if (dungeon_passed_ && dungeon_) {
        auto& shells      = world.edit<ecs::world_view_component>(session_->body()).shells;
        const auto top    = content::tile_floor_div(dungeon_->entrance.y + 4, ecs::chunk::size);
        const auto bottom = content::tile_floor_div(dungeon_->heart.y - 1, ecs::chunk::size);
        shells.visible.half_height = std::max(shells.visible.half_height, top - bottom + 1);
        if (!shot_) {
            shells.visible.radius  = shells.near.radius;
            shells.far_tiles       = 0;
            shells.lookahead_tiles = 0;
        }
    }
    world.system<game::outfit_system>().grant(session_->body());
    register_debug_panels(get_engine(), session_->body(), session_->camera(), day_night_);

    const float32 draw_reach = static_cast<float32>(ecs::default_view_distance) *
        static_cast<float32>(ecs::chunk::size) *
        static_cast<float32>(generator_params_.world_units_per_voxel);

    auto& fog         = get_engine().get_renderer().get_fog_settings();
    fog.near_distance = gfx::fog_near_share * draw_reach;
    fog.far_distance  = gfx::fog_far_share * draw_reach;
}

auto arena_app::model_memory_scene_ready() const -> bool {
    return ground_.has_value() && ground_->is_built() && ground_staffed_ && props_placed_;
}

auto arena_app::model_memory_scene_started() const -> bool {
    return started_;
}

auto arena_app::load_input_bindings_() -> void {
    constexpr log::log_category lc{"arena"};

    auto& mapper  = get_engine().get_world().system<client::local_control_system>().mapper();
    auto bindings = client::load_input_bindings("assets/data/input_bindings.json");
    if (bindings) {
        mapper.set_bindings(std::move(*bindings));
    } else {
        log::warn(lc, "input layout not loaded, built-in keys are used: {}", bindings.error());
    }
    ui_keys_ = client::label_hud_keys(mapper.bindings(), ui_words_);
}

auto arena_app::forward_input_() -> void {
    auto& window = get_engine().get_window();
    auto& mapper = get_engine().get_world().system<client::local_control_system>().mapper();

    window.sub<plat::key_press_event>([this, &mapper](const plat::key_press_event& event) -> bool {
        handle_key_press(event.key);
        if (!screens_.is_open()) {
            mapper.key(event.key, true);
        }
        return true;
    });
    window.sub<plat::key_release_event>([&mapper](const plat::key_release_event& event) -> bool {
        mapper.key(event.key, false);
        return false;
    });
    window.sub<plat::mouse_move_event>(
        [this, &mapper](const plat::mouse_move_event& event) -> bool {
            ui_pointer_       = {static_cast<float32>(event.x), static_cast<float32>(event.y)};
            ui_pointer_moved_ = true;
            if (mouse_captured_) {
                mapper.cursor_at(event.x, event.y);
            }
            return false;
        }
    );
    window.sub<plat::mouse_press_event>(
        [this, &mapper](const plat::mouse_press_event& event) -> bool {
            if (event.button == plat::mouse::buttons::LEFT) {
                ui_pointer_held_ = true;
            }
            if (event.button == plat::mouse::buttons::RIGHT && screens_.is_open()) {
                ui_alt_click_ = true;
            }
            if (mouse_captured_) {
                mapper.button(event.button, true);
            }
            return false;
        }
    );
    window.sub<plat::mouse_release_event>(
        [this, &mapper](const plat::mouse_release_event& event) -> bool {
            if (event.button == plat::mouse::buttons::LEFT) {
                ui_pointer_held_ = false;
            }
            mapper.button(event.button, false);
            return false;
        }
    );
    window.sub<plat::mouse_scroll_event>(
        [this, &mapper](const plat::mouse_scroll_event& event) -> bool {
            if (screens_.is_open()) {
                ui_wheel_ += static_cast<float32>(event.offset_y);
            } else {
                mapper.scroll(static_cast<float32>(event.offset_y));
            }
            return false;
        }
    );
    window.sub<plat::window_focus_event>([&mapper](const plat::window_focus_event& event) -> bool {
        if (!event.focused) {
            mapper.release_all();
        }
        return false;
    });
    window.sub<plat::window_close_event>([this](plat::window_close_event&) -> bool {
        get_engine().shutdown();
        return true;
    });
}

auto arena_app::set_mouse_captured_(
    bool captured
) -> void {
    auto& window = get_engine().get_window();

    mouse_captured_ = captured;
    window.set_cursor_mode(captured ? plat::cursor_modes::DISABLED : plat::cursor_modes::NORMAL);
    window.set_input_mode(plat::input_modes::RAW_MOUSE_MOTION, captured);

    get_engine().get_world().system<client::local_control_system>().mapper().drop_cursor();
}

auto arena_app::staff_ground_() -> void {
    auto& world    = get_engine().get_world();
    auto& fighters = world.system<game::fighter_system>();
    auto& brains   = world.system<game::brain_system>();

    constexpr int32 frames_between = 6;
    const auto posts               = ground_->skeleton_posts();
    if (skeletons_.size() >= posts.size()) {
        ground_staffed_ = true;
        return;
    }
    if (++staffing_wait_ < frames_between) {
        return;
    }
    staffing_wait_ = 0;

    const vec2f post    = posts[skeletons_.size()];
    const bool archer   = ground_->is_archer_post(skeletons_.size());
    const auto skeleton = fighters.spawn_at(
        archer ? game::skeleton_archer_recipe : game::skeleton_recipe, post, 1.0f
    );
    brains.grant(
        skeleton, {.behavior = archer ? game::brain_behavior::ranged : game::brain_behavior::melee}
    );
    brains.set_asleep(skeleton, !skeletons_think_);
    skeletons_.push_back(skeleton);
}

auto arena_app::send_to_posts_() -> void {
    auto& world                   = get_engine().get_world();
    auto& placement               = world.system<game::surface_placement_system>();
    auto& fighters                = world.system<game::fighter_system>();
    constexpr float32 drop_voxels = 1.0f;

    const auto send = [&](ecs::entity fighter, const vec2f& post) {
        fighters.revive(fighter);
        world.edit<ecs::transform_component>(fighter).set_position({post.x, 500.0f, post.y});
        placement.place(fighter, post, drop_voxels);
    };
    revive_allies_();
    send(session_->body(), ground_->player_post());
    const auto posts = ground_->skeleton_posts();
    for (std::size_t index = 0; index < skeletons_.size() && index < posts.size(); ++index) {
        send(skeletons_[index], posts[index]);
    }
    const auto ally_posts = ground_->ally_posts();
    for (std::size_t index = 0; index < allies_.size() && index < ally_posts.size(); ++index) {
        send(allies_[index], ally_posts[index]);
    }
}

namespace {

struct prop_spot final {
    std::string_view prefab;
    std::string_view child;
};

constexpr std::string_view chest_prefab = "p_chest";
constexpr std::string_view altar_prefab = "p_altar";
constexpr std::string_view torch_prefab = "p_torch";
constexpr float32 torch_range           = 12.0f;
constexpr vec3f torch_flame{0.0f, 30.0f, 0.0f};

constexpr std::array<prop_spot, 2> prop_spots{{
    {.prefab = chest_prefab, .child = "lid"},
    {.prefab = altar_prefab, .child = ""},
}};

auto fixture_position(
    const ecs::fixture_spawn& spawn
) -> vec3f {
    return standing_point(spawn.cell, spawn.world_units_per_voxel);
}

auto ally_class(
    const ecs::world& world, std::size_t index
) -> const game::class_def& {
    return world.system<game::fighter_system>().classes().defs()[index];
}

}  // namespace

auto arena_app::spawn_allies_() -> void {
    auto& world             = get_engine().get_world();
    auto& fighters          = world.system<game::fighter_system>();
    const auto posts        = ground_->ally_posts();
    const std::size_t count = fighters.classes().defs().size();
    for (std::size_t index = 0; index < count && index < posts.size(); ++index) {
        const vec2f post = posts[index];
        const auto ally  = fighters.spawn_at({}, post, 1.0f);
        world.system<game::outfit_system>().grant(ally);
        fighters.become(ally, ally_class(world, index).kind);
        auto& brains               = world.system<game::brain_system>();
        game::brain_profile mind   = ally_class(world, index).brain;
        mind.ranged.endless_arrows = true;
        brains.grant(ally, mind);
        brains.follow(ally, session_->body());
        brains.set_asleep(ally, !skeletons_think_);
        allies_.push_back(ally);
    }
    log::info("{} allies stand by the player", allies_.size());
}

auto arena_app::revive_allies_() -> void {
    auto& world = get_engine().get_world();
    for (std::size_t index = 0; index < allies_.size(); ++index) {
        const ecs::entity ally = allies_[index];
        if (!world.get<game::body_status_component>(ally).dead) {
            continue;
        }
        world.system<game::fighter_system>().revive(ally);
        world.system<game::outfit_system>().dress_as(ally, ally_class(world, index).kind);
    }
}

auto arena_app::load_words_() -> void {
    const std::string_view path = ui_in_russian_ ? "assets/lang/ru.json" : "assets/lang/en.json";
    const auto text             = vw::fs::read_text(path);
    if (!text) {
        log::warn("{}", text.error().describe());
        return;
    }
    auto words = ui::text_table::parse(*text);
    if (!words) {
        log::warn("the lines in {} are refused: {}", path, words.error());
        return;
    }
    ui_words_ = std::move(*words);
}

auto arena_app::load_interface_() -> void {
    if (!ui_font_) {
        constexpr std::string_view font_path = "assets/ui/fonts/fusion-pixel-10.bdf";
        const auto started                   = std::chrono::steady_clock::now();
        auto letters =
            vw::fs::read_text(font_path)
                .transform_error([](const vw::fs::file_error& error) { return error.describe(); })
                .and_then([](const std::string& text) { return ui::font::parse_bdf(text); });
        if (letters) {
            const std::chrono::duration<float64, std::milli> spent =
                std::chrono::steady_clock::now() - started;
            log::info(
                "the font {} is read in {:.1f} ms, {} glyphs",
                font_path,
                spent.count(),
                letters->glyph_count()
            );
            ui_font_ = std::make_unique<ui::font>(std::move(*letters));
            ui_glyphs_.emplace(*ui_font_);
        } else {
            log::warn("the font {} is refused: {}", font_path, letters.error());
        }
    }
    load_words_();

    constexpr std::string_view sheet_path  = "assets/ui/ui.png";
    constexpr std::string_view layout_path = "assets/ui/ui.json";

    const auto pixels = gfx::load_png(sheet_path);
    if (!pixels) {
        log::warn("the interface sheet {} did not load", sheet_path);
        return;
    }
    const auto layout = vw::fs::read_text(layout_path);
    if (!layout) {
        log::warn("{}", layout.error().describe());
        return;
    }
    auto described = ui::atlas::parse(*layout);
    if (!described) {
        log::warn("the interface layout {} is refused: {}", layout_path, described.error());
        return;
    }
    if (described->size() !=
        vec2i{static_cast<int32>(pixels->width), static_cast<int32>(pixels->height)}) {
        log::warn(
            "the interface layout says {}x{}, the sheet is {}x{}",
            described->size().x,
            described->size().y,
            pixels->width,
            pixels->height
        );
        return;
    }

    auto& sprites = get_engine().get_renderer().sprites();
    if (ui_sheet_.is_valid()) {
        sprites.replace_sheet(ui_sheet_, *pixels);
    } else {
        ui_sheet_ = sprites.add_sheet(*pixels);
    }
    ui_atlas_ = std::move(*described);
}

auto arena_app::draw_interface_() -> void {
    if (!ui_sheet_.is_valid() || !ui_atlas_) {
        return;
    }
    auto& renderer    = get_engine().get_renderer();
    const auto extent = renderer.get_render_extent();
    const auto shown =
        ui::screen::fit({static_cast<float32>(extent.x), static_cast<float32>(extent.y)});
    ui_canvas_.begin(*ui_atlas_, shown);

    auto& world = get_engine().get_world();
    const client::hud_skin skin{
        .atlas        = &*ui_atlas_,
        .glyphs       = ui_glyphs_ ? &*ui_glyphs_ : nullptr,
        .keys         = &ui_keys_,
        .blocked_word = ui_words_.get("hud.blocked"),
    };
    const auto& camera = get_engine().get_camera();
    const client::hud_view view{
        .view_projection = camera.get_view_projection_matrix(), .eye = camera.get_position()
    };
    client::read_creature_marks(world, session_->body(), ui_marks_);
    client::draw_creature_marks(ui_canvas_, skin, view, ui_marks_);
    client::draw_damage_numbers(ui_canvas_, skin, view, ui_memory_.numbers);
    client::draw_combat_panel(
        ui_canvas_,
        skin,
        client::read_combat_panel(world, session_->body()),
        {.shapes = ui_shapes_, .pieces = &ui_pieces_}
    );

    client::draw_crosshair(ui_canvas_, skin);
    if (!screens_.is_open() && session_->is_placed()) {
        client::hud_skin worded = skin;
        worded.words            = &ui_words_;
        const ecs::entity focus =
            world.system<client::local_control_system>().mapper().peek_frame().focus;
        client::draw_pickup_hint(
            ui_canvas_, worded, client::read_pickup_hint(world, session_->body(), focus)
        );
    }
    draw_screens_();

    if (ui_glyphs_) {
        const std::string_view named = ui_words_.get("language.name");
        ui_canvas_.text(
            *ui_glyphs_,
            named,
            shown
                .place(
                    ui::anchor::top_right,
                    ui_canvas_.measure(*ui_font_, named) * (1.0f / shown.units(1.0f)),
                    {-4.0f, 4.0f}
                )
                .low,
            {.fill = color{248, 220, 132, 255}}
        );
    }

    show_interface_();
}

auto arena_app::show_interface_() -> void {
    auto& sprites = get_engine().get_renderer().sprites();

    if (ui_glyphs_ && ui_glyphs_->revision() != ui_glyphs_shown_) {
        gfx::image_rgba letters;
        letters.width  = static_cast<uint32>(ui::glyph_sheet::side);
        letters.height = static_cast<uint32>(ui::glyph_sheet::side);
        letters.pixels.assign(ui_glyphs_->pixels().begin(), ui_glyphs_->pixels().end());
        if (ui_glyph_sheet_.is_valid()) {
            sprites.replace_sheet(ui_glyph_sheet_, letters);
        } else {
            ui_glyph_sheet_ = sprites.add_sheet(letters);
        }
        ui_glyphs_shown_ = ui_glyphs_->revision();
    }

    const auto quads = ui_canvas_.quads();
    for (std::size_t first = 0; first < quads.size();) {
        std::size_t last = first;
        ui_quads_.clear();
        while (last < quads.size() && quads[last].sheet == quads[first].sheet) {
            const ui::quad& one = quads[last];
            ui_quads_.push_back({
                .low     = one.low,
                .high    = one.high,
                .uv_low  = one.uv_low,
                .uv_high = one.uv_high,
                .tint    = one.tint,
            });
            ++last;
        }
        const gfx::sprite_sheet from = quads[first].sheet == ui::sheet_kind::glyphs ?
            ui_glyph_sheet_ :
            quads[first].sheet == ui::sheet_kind::showcase ?
            get_engine().get_renderer().showcase_sheet() :
            ui_sheet_;
        sprites.submit(from, ui_quads_);
        first = last;
    }

    auto& models = get_engine().get_renderer().showcase();
    for (const client::showcase_piece& piece : ui_pieces_) {
        models.submit(piece.model, piece.placement, piece.facing, piece.cell.low, piece.cell.high);
    }
    ui_pieces_.clear();
}

auto arena_app::update(
    float32 delta_time
) -> void {
    auto& world = get_engine().get_world();

    day_night_.tick(delta_time, get_engine().get_renderer());
    if (ground_) {
        ground_->build_some();
        if (ground_->is_built() && !ground_staffed_) {
            staff_ground_();
        }
        if (ground_->is_built() && !props_placed_) {
            place_props_();
        }
    }

    if (session_->is_placed()) {
        session_->update(delta_time);
        const auto& shown = session_->shown_pose();
        get_engine().get_camera().set_position(shown.position);
        get_engine().get_camera().set_rotation(shown.pitch_degrees, shown.yaw_degrees);
        const auto& grid = world.system<ecs::world_grid_system>();
        if (dungeon_passed_ && dungeon_ && grid.streaming_settled() && grid.light_settled()) {
            *dungeon_passed_ = check_dungeon(world, session_->body(), *dungeon_);
            dungeon_passed_  = nullptr;
            if (!shot_) {
                get_engine().shutdown();
            }
        }
    }
    if (shot_) {
        aim_shot_();
        tick_shot_();
    }

    client::remember_blows(world, session_->body(), ui_memory_, delta_time);
    ui_spin_degrees_ = std::fmod(ui_spin_degrees_ + (delta_time * 60.0f), 360.0f);
    frame_seconds_   = delta_time;

    const bool dead =
        session_->is_placed() && game::fighter_view{world, session_->body()}.status().dead;
    if (was_dead_ && !dead) {
        revive_allies_();
    }
    was_dead_ = dead;
    if (ground_ && !started_ && world.has<game::class_component>(session_->body())) {
        start_ground_();
    }

    for (const game::tick_chest_open& opened :
         world.tick_events<game::tick_chest_open>(chest_cursor_)) {
        if (opened.opener == session_->body() && !dead &&
            (!screens_.is_open() || screens_.shows("inventory"))) {
            open_screen_(std::make_unique<client::inventory_screen>(opened.chest), true);
        }
    }
    if (screens_.shows("class_choice")) {
        return;
    }
    if (dead && !screens_.shows("death")) {
        open_screen_(std::make_unique<client::death_screen>(), true);
    } else if (!dead && screens_.shows("death")) {
        close_screens_();
    }
}

auto arena_app::open_screen_(
    std::unique_ptr<client::screen> shown, bool alone
) -> void {
    const bool was_open = screens_.is_open();
    if (alone) {
        screens_.clear(get_engine().get_world());
    }
    screens_.push(std::move(shown));
    screens_changed_(was_open);
}

auto arena_app::close_screens_() -> void {
    const bool was_open = screens_.is_open();
    screens_.clear(get_engine().get_world());
    screens_changed_(was_open);
}

auto arena_app::screens_changed_(
    bool was_open
) -> void {
    const bool open = screens_.is_open();
    if (open) {
        if (!was_open) {
            captured_before_screens_ = mouse_captured_;
        }
        get_engine().get_world().system<client::local_control_system>().mapper().release_all();
        set_mouse_captured_(false);
    } else if (was_open) {
        set_mouse_captured_(captured_before_screens_);
    }
    ui_step_   = 0;
    ui_accept_ = false;
}

auto arena_app::start_ground_() -> void {
    auto& world = get_engine().get_world();
    started_    = true;
    if (!skeletons_think_) {
        skeletons_think_ = true;
        auto& brains     = world.system<game::brain_system>();
        for (const ecs::entity one : skeletons_) {
            brains.set_asleep(one, false);
        }
        for (const ecs::entity one : allies_) {
            brains.set_asleep(one, false);
        }
    }
    if (allies_.empty()) {
        spawn_allies_();
    }
}

auto arena_app::draw_screens_() -> void {
    auto* top = screens_.top();
    if (top == nullptr) {
        return;
    }
    const auto& window = get_engine().get_window();
    const auto extent  = get_engine().get_renderer().get_render_extent();
    const vec2i size   = window.get_size();
    const vec2f scaling{
        size.x > 0 ? static_cast<float32>(extent.x) / static_cast<float32>(size.x) : 1.0f,
        size.y > 0 ? static_cast<float32>(extent.y) / static_cast<float32>(size.y) : 1.0f,
    };
    client::screen_context at{
        .world  = &get_engine().get_world(),
        .player = &*session_,
        .canvas = &ui_canvas_,
        .skin =
            {.atlas  = &*ui_atlas_,
             .glyphs = ui_glyphs_ ? &*ui_glyphs_ : nullptr,
             .words  = &ui_words_},
        .input =
            {
                .pointer       = {ui_pointer_.x * scaling.x, ui_pointer_.y * scaling.y},
                .pointer_moved = ui_pointer_moved_,
                .pointer_held  = ui_pointer_held_,
                .step          = ui_step_,
                .accept        = ui_accept_,
                .drag_reach    = 4.0f *
                    ui::screen::fit({static_cast<float32>(extent.x),
                                     static_cast<float32>(extent.y)})
                        .units(1.0f),
                .wheel     = ui_wheel_,
                .alt_click = ui_alt_click_,
            },
        .delta_time   = frame_seconds_,
        .hooks        = &screen_hooks_,
        .shapes       = ui_shapes_,
        .pieces       = &ui_pieces_,
        .spin_degrees = ui_spin_degrees_,
    };
    ui_alt_click_     = false;
    ui_wheel_         = 0.0f;
    ui_pointer_moved_ = false;
    ui_step_          = 0;
    ui_accept_        = false;
    if (!top->show(at)) {
        screens_.pop(get_engine().get_world());
        screens_changed_(true);
    }
}

auto arena_app::render(
    float
) -> void {
    if (dungeon_ && shot_) {
        return;
    }
    auto& world = get_engine().get_world();

    if (show_colliders_) {
        auto& renderer = get_engine().get_renderer();
        renderer.draw_colliders(world);

        debug_shapes_.clear();
        client::collect_debug_shapes(world, debug_shapes_);
        for (const client::debug_shape& one : debug_shapes_) {
            renderer.draw_box(physics::box_placing(one.box), one.box.half * 2.0f, one.tint);
        }
        if (const auto* grid = world.system<ecs::world_grid_system>().grid()) {
            const ecs::grid_voxels voxels{*grid};
            const auto& physics = world.system<ecs::physics_system>();
            std::vector<physics::body_contact> touching;
            world.for_each<ecs::collider_component, ecs::rigid_body_component>(
                [&](ecs::entity ent,
                    const ecs::collider_component& col,
                    const ecs::rigid_body_component&) {
                    physics.space().touching(
                        &voxels, physics.body_of(ent), col.collides_with, touching
                    );
                    for (const auto& one : touching) {
                        const color tint = one.is_voxel() ? colors::amber_8 : colors::red_8;
                        for (uint32 index = 0; index < one.manifold.count; ++index) {
                            const vec3f at = one.manifold.points[index].position;
                            renderer.draw_box(
                                at - vec3f{0.5f, 0.5f, 0.5f}, {1.0f, 1.0f, 1.0f}, tint
                            );
                            renderer.draw_line(at, at + one.manifold.normal * 4.0f, tint);
                        }
                    }
                }
            );
        }
        if (session_->is_placed()) {
            const auto& probe =
                world.get<ecs::rigid_body_state_component>(session_->body()).ride_probe;
            const auto& placed = world.get<ecs::transform_component>(session_->body());
            const vec3f shown =
                ecs::shown_position_of(world, session_->body()) - placed.get_position();
            if (probe.looks_ahead) {
                renderer.draw_box(probe.ahead_corner + shown, probe.size, colors::red_8);
            }
            if (probe.looks_behind) {
                renderer.draw_box(probe.behind_corner + shown, probe.size, colors::blue_8);
            }
        }
    }

    draw_interface_();

    render_debug_hud(
        get_engine(), debug_keys_, mouse_captured_, ground_ ? ground_->built_share() : 1.0F
    );
}

auto arena_app::load_assets() -> game::item_catalog {
    auto loaded = game::item_catalog::load("assets/data/items.json");
    if (!loaded) {
        log::warn("the item catalog is refused: {}", loaded.error());
    }
    game::item_catalog items = loaded ? std::move(*loaded) : game::item_catalog{};
    client::load_content(assets_, items);
    for (const prop_spot& prop : prop_spots) {
        assets_.load_prefab(
            std::string{prop.prefab},
            vw::content::asset_ref{std::format("prefabs/{}.vox", prop.prefab)}
        );
    }
    assets_.load_prefab(
        std::string{torch_prefab},
        vw::content::asset_ref{std::format("prefabs/{}.vox", torch_prefab)}
    );
    ui_shapes_.clear();
    for (const game::item_template& kind : items.kinds()) {
        ui_shapes_.push_back(client::shape_showcase(assets_, kind.looks.showcase));
    }
    return items;
}

auto arena_app::make_node_(
    std::string_view prefab, std::string_view name
) -> ecs::entity {
    auto& world = get_engine().get_world();
    const auto made =
        world.create()
            .with<ecs::hierarchy_component>()
            .with<ecs::transform_component>()
            .with<ecs::spatial_component>()
            .get_entity();
    ecs::apply_node(world, made, assets_.get_entity(prefab, name), assets_.library());
    return made;
}

auto arena_app::seat_fixture_(
    ecs::entity made
) -> void {
    if (!props_placed_) {
        unseated_fixtures_.push_back(made);
        return;
    }
    auto& world    = get_engine().get_world();
    const vec3f at = world.get<ecs::transform_component>(made).get_position();
    world.system<game::surface_placement_system>().place_fixture(made, {at.x, at.z}, 1.0f);
}

// см. docs/architecture/world.md#хранилище-мира
auto arena_app::register_fixture_kinds_() -> void {
    auto& kinds = get_engine().get_world().system<ecs::world_grid_system>().fixture_kinds();
    kinds.add(
        std::string{altar_fixture}, [this](ecs::world& world, const ecs::fixture_spawn& spawn) {
            const auto made = make_node_(altar_prefab, "root");
            world.edit<ecs::transform_component>(made).set_position(fixture_position(spawn));
            seat_fixture_(made);
            return made;
        }
    );
    kinds.add(
        std::string{torch_fixture}, [this](ecs::world& world, const ecs::fixture_spawn& spawn) {
            const auto made = make_node_(torch_prefab, "root");
            world.modify(made).with<ecs::light_component>();
            world.edit<ecs::light_component>(made) = {.range = torch_range, .offset = torch_flame};
            world.edit<ecs::transform_component>(made).set_position(fixture_position(spawn));
            seat_fixture_(made);
            return made;
        }
    );
    kinds.add(
        std::string{chest_fixture}, [this](ecs::world& world, const ecs::fixture_spawn& spawn) {
            chest_     = make_node_(chest_prefab, "root");
            chest_lid_ = make_node_(chest_prefab, "lid");
            world.edit<ecs::transform_component>(chest_).set_position(fixture_position(spawn));
            world.system<ecs::hierarchy_system>().set_parent(chest_lid_, chest_);
            world.system<game::chest_system>().make_chest(chest_, chest_prefab);
            seat_fixture_(chest_);
            return chest_;
        }
    );
}

auto arena_app::place_props_() -> void {
    props_placed_ = true;
    auto& world   = get_engine().get_world();
    auto unseated = std::exchange(unseated_fixtures_, {});
    for (const ecs::entity made : unseated) {
        if (world.registry().alive(made)) {
            seat_fixture_(made);
        }
    }
}

auto arena_app::place_chest_() -> void {
    auto& world = get_engine().get_world();
    auto& gs    = world.system<ecs::world_grid_system>();
    if (chest_.is_valid() && world.registry().alive(chest_)) {
        if (screens_.shows("inventory")) {
            close_screens_();
        }
        static_cast<void>(gs.remove_fixture(chest_));
    }
    const auto spot =
        std::ranges::find(arena_fixture_spots(), chest_fixture, &arena_fixture_spot::kind);
    const vec2i column{spot->offset.x, spot->offset.y};
    const auto surface = gs.grid()->get_surface_voxel_y(column.x, column.y);
    if (!surface) {
        return;
    }
    static_cast<void>(
        gs.place_fixture({.kind = std::string{chest_fixture}}, {column.x, *surface + 1, column.y})
    );
}

auto arena_app::handle_key_press(
    plat::keyboard::keys key
) -> void {
    auto& world = get_engine().get_world();
    switch (key) {
        case plat::keyboard::keys::ESCAPE:
            if (!screens_.is_open()) {
                open_screen_(std::make_unique<client::game_menu_screen>());
            } else if (screens_.top()->closes_on_escape()) {
                const bool was_open = screens_.is_open();
                screens_.pop(world);
                screens_changed_(was_open);
            }
            break;
        case plat::keyboard::keys::TAB:
            if (!screens_.is_open() && session_->is_placed()) {
                open_screen_(std::make_unique<client::inventory_screen>());
            } else if (screens_.shows("inventory")) {
                close_screens_();
            }
            break;
        case plat::keyboard::keys::LEFT:
        case plat::keyboard::keys::A:
            ui_step_ += screens_.is_open() ? screens_.top()->step(-1, 0) : 0;
            break;
        case plat::keyboard::keys::RIGHT:
        case plat::keyboard::keys::D:
            ui_step_ += screens_.is_open() ? screens_.top()->step(1, 0) : 0;
            break;
        case plat::keyboard::keys::UP:
        case plat::keyboard::keys::W:
            ui_step_ += screens_.is_open() ? screens_.top()->step(0, -1) : 0;
            break;
        case plat::keyboard::keys::DOWN:
        case plat::keyboard::keys::S:
            ui_step_ += screens_.is_open() ? screens_.top()->step(0, 1) : 0;
            break;
        case plat::keyboard::keys::ENTER:
        case plat::keyboard::keys::SPACE:
            ui_accept_ = screens_.is_open();
            break;
        default:
            break;
    }
    const auto found = std::ranges::find(debug_keys_, key, &debug_key::key);
    if (found != debug_keys_.end()) {
        found->act();
    }
}

auto arena_app::throw_debug_thing_() -> void {
    if (!session_->is_placed()) {
        return;
    }
    auto& world       = get_engine().get_world();
    const auto& items = world.resource<game::item_catalog>();
    const auto& feet  = world.get<ecs::transform_component>(session_->body());
    const vec3f ahead = math::rotation_matrix(feet.get_rotation()) * vec3f{0.0f, 0.0f, 1.0f};
    const auto rolled = [&] {
        auto& dice        = world.system<game::dice_system>().dice_for(game::dice_stream::app);
        const auto last   = static_cast<uint32>(items.kinds().size() - 1);
        const uint32 kind = dice.whole(0, last);
        const auto rarity = static_cast<game::item_rarity>(dice.whole(0, 2));
        game::item made   = items.roll(kind, rarity, dice);
        made.count        = dice.whole(1, items.kinds()[kind].stack.bag);
        return made;
    };
    auto& drops     = world.system<game::ground_item_system>();
    const vec3f out = feet.get_position() + (ahead * 20.0f) + vec3f{0.0f, 18.0f, 0.0f};
    if (++drops_thrown_ % 3 == 0) {
        static_cast<void>(world.system<game::loot_drop_system>().loot(
            out + (ahead * 30.0f), {.who = "debug", .tier = 2}, session_->body()
        ));
    } else {
        static_cast<void>(drops.drop(out, rolled(), (ahead * 60.0f) + vec3f{0.0f, 60.0f, 0.0f}));
    }
}

auto arena_app::reset_ground_() -> void {
    if (ground_staffed_) {
        send_to_posts_();
    }
    if (props_placed_) {
        place_chest_();
    }
}

auto arena_app::revive_everyone_() -> void {
    if (!session_->is_placed()) {
        return;
    }
    auto& world    = get_engine().get_world();
    auto& fighters = world.system<game::fighter_system>();
    fighters.revive(session_->body());
    for (const ecs::entity risen : skeletons_) {
        fighters.revive(risen);
    }
    revive_allies_();
}

auto arena_app::toggle_brains_() -> void {
    auto& world      = get_engine().get_world();
    auto& brains     = world.system<game::brain_system>();
    skeletons_think_ = !skeletons_think_;
    for (const ecs::entity one : skeletons_) {
        brains.set_asleep(one, !skeletons_think_);
    }
    for (const ecs::entity one : allies_) {
        brains.set_asleep(one, !skeletons_think_);
    }
}

auto arena_app::aim_shot_() -> void {
    const auto* grid = get_engine().get_world().system<ecs::world_grid_system>().grid();
    if (grid == nullptr) {
        return;
    }

    const shot_pose& pose = shot_->pose;
    const auto unit       = static_cast<float32>(grid->world_units_per_voxel());
    const vec2f post      = player_post_;
    const vec2f eye{
        post.x + (pose.from_post_voxels.x * unit), post.y + (pose.from_post_voxels.y * unit)
    };

    const auto surface = grid->get_surface_voxel_y(
        static_cast<int32>(std::floor(eye.x / unit)), static_cast<int32>(std::floor(eye.y / unit))
    );
    if (!surface) {
        return;
    }

    auto& camera = get_engine().get_camera();
    camera.set_position(
        {eye.x, (static_cast<float32>(*surface + 1) + pose.above_ground_voxels) * unit, eye.y}
    );
    camera.set_rotation(pose.pitch_degrees, pose.yaw_degrees);
}

auto arena_app::tick_shot_() -> void {
    constexpr log::log_category lc{"arena"};

    auto& renderer     = get_engine().get_renderer();
    const auto backlog = renderer.get_mesh_backlog();
    const bool meshing =
        !backlog.waiting.empty() || !backlog.meshing.empty() || !backlog.writing.empty();
    const auto& grid = get_engine().get_world().system<ecs::world_grid_system>();
    const bool ready =
        dungeon_ ? session_->is_placed() && grid.streaming_settled() : model_memory_scene_ready();
    if (!ready || renderer.has_pending_meshes() || meshing || !grid.light_settled()) {
        shot_frames_ = 0;
        return;
    }
    if (++shot_frames_ < shot_->settle_frames) {
        return;
    }
    if (!shot_requested_) {
        shot_requested_ = renderer.request_capture({});
        return;
    }

    const auto frame = renderer.take_capture();
    if (!frame) {
        return;
    }

    if (const auto encoded = gfx::encode_png(*frame)) {
        if (const auto saved = fs::write_bytes(shot_->path, *encoded); saved) {
            log::info(lc, "frame written to {}", shot_->path.string());
        } else {
            log::error(lc, "cannot write frame: {}", saved.error().describe());
        }
    } else {
        log::warn(lc, "the frame could not be encoded");
    }
    get_engine().shutdown();
}

}  // namespace vw::arena
