module vw.arena;

import std;

import vw.core;
import vw.asset;
import vw.ecs;
import vw.world;
import vw.physics;
import vw.game;
import vw.platform;
import vw.gfx;

namespace vw::arena {

namespace {

constexpr float32 day_length_seconds = 300.0f;
constexpr uint64 arena_seed          = 0x5EED0A2E4AULL;

auto player_shadow() -> ecs::blob_shadow_component {
    return ecs::blob_shadow_component{10.0f, 48.0f, 0.6f};
}

}  // namespace

arena_app::arena_app(
    gfx::engine& eng
)
    : app{eng}
    , model_library_(
          eng.get_world().resource<asset::model_registry>(), eng.get_voxel_registry(), "assets"
      )
    , assets_(parser_, model_library_)
    , camera_controller_(
          get_engine().get_camera(),
          get_engine().get_world(),
          gfx::third_person_camera_params{
              .arm_length     = 80.0f,
              .arm_length_min = 10.0f,
              .arm_length_max = 200.0f,
              .target_offset  = {0.0f, 36.5f, 0.0f},
              .zoom_speed     = 5.0f,
              .collision_skin = 3.0f,
              .pivot_rise     = 0.0f,
              .probe_radius   = 4.0f,
              .height_follow_seconds = 0.1f
          }
      ) {
    get_engine().get_debug_tool().set_visible(true);
    load_interface_();
    day_night_.set_day_length_seconds(day_length_seconds);
    day_night_.apply(get_engine().get_renderer());

    load_assets();

    auto& world = get_engine().get_world();
    auto effects = game::vfx_catalog::load("assets/data/vfx.json", world.voxel_types());
    if (!effects) {
        log::warn("the effect catalog is refused: {}", effects.error());
    }
    auto loot = game::loot_catalog::load("assets/data/loot.json", items_);
    if (!loot) {
        log::warn("the loot rules are refused: {}", loot.error());
    }
    game::install_systems(
        world, assets_, items_, effects ? std::move(*effects) : game::vfx_catalog{},
        loot ? std::move(*loot) : game::loot_catalog{}
    );
    world.system<game::dice_system>().set_seed(arena_seed);
    log::info("the arena rolls its dice from seed {:#x}", arena_seed);

    load_input_bindings_();
    forward_input_();
    set_mouse_captured_(true);
    show_overlay_(overlay_kind::class_choice);

    const auto result = setup_world_grid(get_engine());
    generator_params_ = result.generator_params;

    ground_.emplace(world, vec2i{0, 0});
    const vec2f post = ground_->player_post();

    player_ = world.system<game::fighter_system>().spawn();
    world.system<game::outfit_system>().grant(player_);
    world.modify(player_).with(player_shadow());
    world.system<ecs::transform_system>().modify(player_).set_position({post.x, 500.0f, post.y});
    world.system<game::surface_placement_system>().place(player_, post);
    world.system<game::control_system>().control_locally(player_);
    register_debug_panels(get_engine(), player_, camera_controller_, day_night_);

    const float32 draw_reach = static_cast<float32>(ecs::default_view_distance) *
                               static_cast<float32>(ecs::chunk::size) *
                               static_cast<float32>(generator_params_.world_units_per_voxel);

    auto& fog         = get_engine().get_renderer().get_fog_settings();
    fog.near_distance = ecs::fog_near_share * draw_reach;
    fog.far_distance  = ecs::fog_far_share * draw_reach;
}

auto arena_app::load_input_bindings_() -> void {
    constexpr log::log_category lc{"arena"};

    auto bindings = game::load_input_bindings("assets/data/input_bindings.json");
    if (!bindings) {
        log::warn(lc, "input layout not loaded, built-in keys are used: {}", bindings.error());
        return;
    }

    get_engine().get_world().system<game::control_system>().mapper().set_bindings(
        std::move(*bindings)
    );
}

auto arena_app::forward_input_() -> void {
    auto& window = get_engine().get_window();
    auto& mapper = get_engine().get_world().system<game::control_system>().mapper();

    window.sub<plat::key_press_event>([this, &mapper](const plat::key_press_event& event) -> bool {
        handle_key_press(event.key);
        if (overlay_ == overlay_kind::none) {
            mapper.key(event.key, true);
        }
        return true;
    });
    window.sub<plat::key_release_event>([this, &mapper](const plat::key_release_event& event) -> bool {
        mapper.key(event.key, false);
        return false;
    });
    window.sub<plat::mouse_move_event>([this, &mapper](const plat::mouse_move_event& event) -> bool {
        ui_pointer_       = {static_cast<float32>(event.x), static_cast<float32>(event.y)};
        ui_pointer_moved_ = true;
        if (mouse_captured_) {
            mapper.cursor_at(event.x, event.y);
        }
        return false;
    });
    window.sub<plat::mouse_press_event>([this, &mapper](const plat::mouse_press_event& event) -> bool {
        if (event.button == plat::mouse::buttons::LEFT) {
            ui_pointer_held_ = true;
        }
        if (event.button == plat::mouse::buttons::RIGHT && overlay_ != overlay_kind::none) {
            ui_alt_click_ = true;
        }
        if (mouse_captured_) {
            mapper.button(event.button, true);
        }
        return false;
    });
    window.sub<plat::mouse_release_event>([this, &mapper](const plat::mouse_release_event& event) -> bool {
        if (event.button == plat::mouse::buttons::LEFT) {
            ui_pointer_held_ = false;
        }
        mapper.button(event.button, false);
        return false;
    });
    window.sub<plat::mouse_scroll_event>([this, &mapper](const plat::mouse_scroll_event& event) -> bool {
        if (overlay_ != overlay_kind::none) {
            ui_wheel_ += static_cast<float32>(event.offset_y);
        } else {
            mapper.scroll(static_cast<float32>(event.offset_y));
        }
        return false;
    });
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

    get_engine().get_world().system<game::control_system>().mapper().drop_cursor();
}

// см. docs/ENGINE.md#полигон-арены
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
    const auto skeleton =
        fighters.spawn(archer ? game::skeleton_archer_recipe : game::skeleton_recipe);
    minds_.push_back({
        .behavior = archer ? game::brain_behavior::ranged : game::brain_behavior::melee,
    });
    world.modify(skeleton).with(player_shadow());
    world.system<ecs::transform_system>().modify(skeleton).set_position({post.x, 500.0f, post.y});
    world.system<game::surface_placement_system>().place(skeleton, post, 1.0f);
    if (skeletons_think_) {
        brains.grant(skeleton, minds_.back());
    }
    skeletons_.push_back(skeleton);
}

auto arena_app::send_to_posts_() -> void {
    auto& world      = get_engine().get_world();
    auto& placement  = world.system<game::surface_placement_system>();
    auto& transforms = world.system<ecs::transform_system>();
    auto& combat     = world.system<game::combat_system>();
    auto& reactions  = world.system<game::humanoid_reaction_system>();
    constexpr float32 drop_voxels = 1.0f;

    const auto send = [&](ecs::entity fighter, const vec2f& post) {
        combat.restore(fighter);
        static_cast<void>(reactions.revive(fighter));
        world.system<ecs::physics_system>().modify(fighter).set_velocity({0.0f, 0.0f, 0.0f});
        transforms.modify(fighter).set_position({post.x, 500.0f, post.y});
        placement.place(fighter, post, drop_voxels);
    };
    revive_allies_();
    send(player_, ground_->player_post());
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
    float32 aside = 0.0f;
    float32 ahead = 0.0f;
};

constexpr std::string_view chest_prefab = "p_chest";

constexpr std::array<prop_spot, 2> prop_spots{{
    {.prefab = "p_chest", .child = "lid", .aside = -40.0f, .ahead = 40.0f},
    {.prefab = "p_altar", .child = "", .aside = 35.0f, .ahead = 40.0f},
}};

constexpr std::array<game::class_kind, 2> ally_classes{
    game::class_kind::warrior,
    game::class_kind::archer,
};

auto ally_mind(
    game::class_kind kind
) -> game::brain_profile {
    if (kind == game::class_kind::archer) {
        return {
            .behavior      = game::brain_behavior::ranged,
            .leader_offset = {50.0f, 40.0f},
            .skills        = game::archer_skills(),
        };
    }
    return {
        .behavior      = game::brain_behavior::melee,
        .charges_heavy = true,
        .leader_offset = {-50.0f, 40.0f},
        .skills        = game::warrior_skills(),
    };
}

auto whole_file(std::string_view path) -> std::string {
    std::ifstream file{std::string{path}, std::ios::binary};
    return {std::istreambuf_iterator<char>{file}, std::istreambuf_iterator<char>{}};
}

}  // namespace

// см. docs/ENGINE.md#союзники-в-арене
auto arena_app::spawn_allies_() -> void {
    auto& world      = get_engine().get_world();
    auto& fighters   = world.system<game::fighter_system>();
    const auto posts = ground_->ally_posts();
    for (std::size_t index = 0; index < ally_classes.size() && index < posts.size(); ++index) {
        const vec2f post = posts[index];
        const auto ally  = fighters.spawn();
        world.system<game::outfit_system>().grant(ally);
        world.modify(ally).with(player_shadow());
        world.system<ecs::transform_system>().modify(ally).set_position({post.x, 500.0f, post.y});
        world.system<game::surface_placement_system>().place(ally, post, 1.0f);
        fighters.become(ally, ally_classes[index]);
        if (skeletons_think_) {
            world.system<game::brain_system>().grant(ally, ally_mind(ally_classes[index]));
            world.system<game::brain_system>().follow(ally, player_);
        }
        allies_.push_back(ally);
    }
    log::info("{} allies stand by the player", allies_.size());
}

auto arena_app::revive_allies_() -> void {
    auto& world = get_engine().get_world();
    for (std::size_t index = 0; index < allies_.size(); ++index) {
        const ecs::entity ally = allies_[index];
        if (!world.get<game::humanoid_component>(ally).is_dead()) {
            continue;
        }
        world.system<game::combat_system>().restore(ally);
        static_cast<void>(world.system<game::humanoid_reaction_system>().revive(ally));
        world.system<game::outfit_system>().dress_as(ally, ally_classes[index]);
    }
}

auto arena_app::refill_quivers_() -> void {
    auto& world       = get_engine().get_world();
    auto& outfit      = world.system<game::outfit_system>();
    const auto arrows = outfit.catalog().find("arrows");
    if (!arrows) {
        return;
    }
    for (const ecs::entity ally : allies_) {
        if (world.get<game::humanoid_component>(ally).is_dead() ||
            outfit.count_of(ally, *arrows) > 0) {
            continue;
        }
        game::item quiver = outfit.catalog().plain(*arrows);
        quiver.count      = std::max(outfit.catalog().kind(*arrows).stack, 1U);
        static_cast<void>(outfit.give(ally, quiver));
    }
}

// см. docs/ui.md#строки-по-ключам
auto arena_app::load_words_() -> void {
    const std::string_view path = ui_in_russian_ ? "assets/lang/ru.json" : "assets/lang/en.json";
    auto words = ui::text_table::parse(whole_file(path));
    if (!words) {
        log::warn("the lines in {} are refused: {}", path, words.error());
        return;
    }
    ui_words_ = std::move(*words);
}

// см. docs/ui.md#атлас
auto arena_app::load_interface_() -> void {
    if (!ui_font_) {
        constexpr std::string_view font_path = "assets/ui/fonts/fusion-pixel-10.bdf";
        const auto started                   = std::chrono::steady_clock::now();
        auto letters                         = ui::font::parse_bdf(whole_file(font_path));
        if (letters) {
            const std::chrono::duration<float64, std::milli> spent = std::chrono::steady_clock::now() - started;
            log::info("the font {} is read in {:.1f} ms, {} glyphs", font_path, spent.count(), letters->glyph_count());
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
    auto described = ui::atlas::parse(whole_file(layout_path));
    if (!described) {
        log::warn("the interface layout {} is refused: {}", layout_path, described.error());
        return;
    }
    if (described->size() != vec2i{static_cast<int32>(pixels->width), static_cast<int32>(pixels->height)}) {
        log::warn(
            "the interface layout says {}x{}, the sheet is {}x{}", described->size().x,
            described->size().y, pixels->width, pixels->height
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
    const auto shown  = ui::screen::fit({static_cast<float32>(extent.x), static_cast<float32>(extent.y)});
    ui_canvas_.begin(*ui_atlas_, shown);

    auto& world = get_engine().get_world();
    const game::hud_skin skin{
        .atlas        = &*ui_atlas_,
        .glyphs       = ui_glyphs_ ? &*ui_glyphs_ : nullptr,
        .blocked_word = ui_words_.get("hud.blocked"),
    };
    const auto& camera = get_engine().get_camera();
    const game::hud_view view{
        .view_projection = camera.get_view_projection_matrix(), .eye = camera.get_position()
    };
    game::read_creature_marks(world, player_, ui_marks_);
    game::draw_creature_marks(ui_canvas_, skin, view, ui_marks_);
    game::draw_damage_numbers(ui_canvas_, skin, view, ui_memory_.numbers);
    game::draw_combat_panel(
        ui_canvas_, skin, game::read_combat_panel(world, player_), {.shapes = ui_shapes_, .pieces = &ui_pieces_}
    );

    game::draw_crosshair(ui_canvas_, skin);
    if (overlay_ == overlay_kind::none && is_player_placed_()) {
        game::hud_skin worded = skin;
        worded.words          = &ui_words_;
        const ecs::entity focus = world.system<game::control_system>().mapper().peek_frame().focus;
        game::draw_pickup_hint(ui_canvas_, worded, game::read_pickup_hint(world, player_, focus));
    }
    if (overlay_ != overlay_kind::none) {
        draw_overlay_();
    }

    if (ui_glyphs_) {
        const std::string_view named = ui_words_.get("language.name");
        ui_canvas_.text(
            *ui_glyphs_, named,
            shown.place(
                ui::anchor::top_right, ui_canvas_.measure(*ui_font_, named) * (1.0f / shown.units(1.0f)),
                {-4.0f, 4.0f}
            ).low,
            {.fill = color{248, 220, 132, 255}}
        );
    }

    show_interface_();
}

// см. docs/ui.md#слои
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
                .low = one.low, .high = one.high, .uv_low = one.uv_low, .uv_high = one.uv_high,
                .tint = one.tint,
            });
            ++last;
        }
        const gfx::sprite_sheet from = quads[first].sheet == ui::sheet_kind::glyphs ? ui_glyph_sheet_
            : quads[first].sheet == ui::sheet_kind::showcase ? get_engine().get_renderer().showcase_sheet()
            : ui_sheet_;
        sprites.submit(from, ui_quads_);
        first = last;
    }

    auto& models = get_engine().get_renderer().showcase();
    for (const game::showcase_piece& piece : ui_pieces_) {
        models.submit(*piece.model, piece.placement, piece.facing, piece.cell.low, piece.cell.high);
    }
    ui_pieces_.clear();
}

auto arena_app::is_player_placed_() const -> bool {
    return !get_engine().get_world().system<game::surface_placement_system>().is_waiting(player_);
}

// см. docs/ui.md#числа-урона
auto arena_app::update(
    float32 delta_time
) -> void {
    auto& world = get_engine().get_world();
    game::remember_blows(world, player_, ui_memory_, delta_time);
    ui_refusal_left_ = std::max(ui_refusal_left_ - delta_time, 0.0f);
    ui_spin_degrees_ = std::fmod(ui_spin_degrees_ + (delta_time * 60.0f), 360.0f);

    const bool dead = is_player_placed_() && game::fighter_view{world, player_}.body().is_dead();
    dead_seconds_   = dead ? dead_seconds_ + delta_time : 0.0f;

    for (const game::tick_chest_open& opened : world.tick_events<game::tick_chest_open>(chest_cursor_)) {
        if (opened.opener == player_ && !dead &&
            (overlay_ == overlay_kind::none || overlay_ == overlay_kind::inventory)) {
            ui_slots_.reset();
            show_overlay_(overlay_kind::inventory);
            ui_chest_ = opened.chest;
        }
    }
    if (ui_chest_.is_valid()) {
        const auto* chest = world.try_get<ecs::transform_component>(ui_chest_);
        const auto* own   = world.try_get<ecs::transform_component>(player_);
        constexpr float32 leave_share = 1.5f;
        const float32 reach = world.system<game::interaction_system>().tuning().reach * leave_share;
        if (chest == nullptr || own == nullptr ||
            math::length(chest->get_position() - own->get_position()) > reach) {
            show_overlay_(overlay_kind::none);
        }
    }
    if (overlay_ == overlay_kind::class_choice) {
        return;
    }
    if (dead && overlay_ != overlay_kind::death) {
        show_overlay_(overlay_kind::death);
    } else if (!dead && overlay_ == overlay_kind::death) {
        show_overlay_(overlay_kind::none);
    }
}

// см. docs/ui.md#меню-игры
auto arena_app::show_overlay_(
    overlay_kind wanted
) -> void {
    if (wanted == overlay_) {
        return;
    }
    const bool was_shown = overlay_ != overlay_kind::none;
    overlay_             = wanted;
    if (ui_chest_.is_valid()) {
        get_engine().get_world().system<game::drop_system>().close(ui_chest_);
    }
    ui_chest_ = ecs::invalid_entity;
    if (wanted != overlay_kind::none) {
        if (!was_shown) {
            captured_before_overlay_ = mouse_captured_;
        }
        get_engine().get_world().system<game::control_system>().mapper().release_all();
        set_mouse_captured_(false);
        ui_buttons_.reset();
    } else {
        set_mouse_captured_(captured_before_overlay_);
    }
    ui_step_   = 0;
    ui_accept_ = false;
}

// см. docs/ui.md#выбор-класса
auto arena_app::start_as_(
    game::class_kind chosen
) -> void {
    auto& world = get_engine().get_world();
    world.system<game::fighter_system>().become(player_, chosen);
    if (!skeletons_think_) {
        skeletons_think_ = true;
        auto& brains     = world.system<game::brain_system>();
        for (std::size_t index = 0; index < skeletons_.size(); ++index) {
            brains.grant(skeletons_[index], minds_[index]);
        }
        for (std::size_t index = 0; index < allies_.size(); ++index) {
            brains.grant(allies_[index], ally_mind(ally_classes[index]));
            brains.follow(allies_[index], player_);
        }
    }
    if (allies_.empty()) {
        spawn_allies_();
    }
    show_overlay_(overlay_kind::none);
}

// см. docs/ui.md#экран-смерти
auto arena_app::respawn_player_() -> void {
    auto& world = get_engine().get_world();
    world.system<game::combat_system>().restore(player_);
    static_cast<void>(world.system<game::humanoid_reaction_system>().revive(player_));
    revive_allies_();
    show_overlay_(overlay_kind::none);
}

auto arena_app::draw_overlay_() -> void {
    constexpr float32 death_fade_seconds = 1.5f;
    const auto& window  = get_engine().get_window();
    const auto extent   = get_engine().get_renderer().get_render_extent();
    const vec2i size    = window.get_size();
    const vec2f scaling{
        size.x > 0 ? static_cast<float32>(extent.x) / static_cast<float32>(size.x) : 1.0f,
        size.y > 0 ? static_cast<float32>(extent.y) / static_cast<float32>(size.y) : 1.0f,
    };
    const ui::menu_input input{
        .pointer       = {ui_pointer_.x * scaling.x, ui_pointer_.y * scaling.y},
        .pointer_moved = ui_pointer_moved_,
        .pointer_held  = ui_pointer_held_,
        .step          = ui_step_,
        .accept        = ui_accept_,
        .drag_reach    = 4.0f * ui::screen::fit({static_cast<float32>(extent.x), static_cast<float32>(extent.y)}).units(1.0f),
        .wheel         = ui_wheel_,
        .alt_click     = ui_alt_click_,
    };
    ui_alt_click_     = false;
    ui_wheel_         = 0.0f;
    ui_pointer_moved_ = false;
    ui_step_          = 0;
    ui_accept_        = false;

    const game::hud_skin skin{
        .atlas = &*ui_atlas_, .glyphs = ui_glyphs_ ? &*ui_glyphs_ : nullptr, .words = &ui_words_
    };
    if (overlay_ != overlay_kind::inventory) {
        ui_doll_radius_ = 0.0f;
    }
    if (overlay_ == overlay_kind::inventory) {
        auto& world = get_engine().get_world();
        ui_doll_    = game::read_doll(world, player_);
        if (ui_doll_radius_ <= 0.0f) {
            ui_doll_centre_ = ui_doll_.centre;
            ui_doll_radius_ = ui_doll_.radius;
        }
        ui_doll_.centre = ui_doll_centre_;
        ui_doll_.radius = ui_doll_radius_;
        const auto picked = game::draw_inventory(
            ui_canvas_, skin, ui_slots_, input, game::read_inventory(world, player_, ui_chest_),
            {
                .refusal    = ui_refusal_left_ > 0.0f ? ui_refusal_ : std::string_view{},
                .stats_open  = ui_stats_open_,
                .stats_first = ui_stats_first_,
                .models     = {
                    .shapes = ui_shapes_, .pieces = &ui_pieces_, .spin_degrees = ui_spin_degrees_,
                    .doll = &ui_doll_,
                },
            }
        );
        ui_stats_first_ = picked.stats_first;
        if (picked.what == game::inventory_choice::kind::toggle_stats) {
            ui_stats_open_ = !ui_stats_open_;
        }
        const game::outfit_system::outcome done = game::apply_inventory_choice(world, player_, ui_chest_, picked);
        if (!done) {
            ui_refusal_ = done.error() == game::wear_refusal::not_for_class ? "wear.not_for_class"
                : done.error() == game::wear_refusal::not_worn                ? "wear.not_worn"
                : done.error() == game::wear_refusal::not_pocketable          ? "wear.not_pocketable"
                : done.error() == game::wear_refusal::locked                  ? "wear.locked"
                                                                              : "wear.no_room";
            ui_refusal_left_ = 2.0f;
        }
        return;
    }
    auto chosen = game::menu_choice::none;
    if (overlay_ == overlay_kind::class_choice) {
        chosen = game::draw_class_choice(
            ui_canvas_, skin, ui_buttons_, input,
            {
                .title   = ui_words_.get("start.title"),
                .warrior = ui_words_.get("class.warrior"),
                .archer  = ui_words_.get("class.archer"),
            }
        );
    } else if (overlay_ == overlay_kind::death) {
        chosen = game::draw_death_screen(
            ui_canvas_, skin, ui_buttons_, input,
            {
                .title   = ui_words_.get("death.title"),
                .respawn = ui_words_.get("death.respawn"),
                .quit    = ui_words_.get("menu.quit"),
            },
            dead_seconds_ / death_fade_seconds
        );
    } else {
        const std::string language =
            std::format("{}: {}", ui_words_.get("menu.language"), ui_words_.get("language.name"));
        chosen = game::draw_game_menu(
            ui_canvas_, skin, ui_buttons_, input,
            {
                .title    = ui_words_.get("menu.title"),
                .resume   = ui_words_.get("menu.resume"),
                .language = language,
                .quit     = ui_words_.get("menu.quit"),
            }
        );
    }

    if (chosen == game::menu_choice::resume) {
        show_overlay_(overlay_kind::none);
    } else if (chosen == game::menu_choice::language) {
        ui_in_russian_ = !ui_in_russian_;
        load_words_();
    } else if (chosen == game::menu_choice::respawn) {
        respawn_player_();
    } else if (chosen == game::menu_choice::quit) {
        get_engine().shutdown();
    } else if (chosen == game::menu_choice::warrior) {
        start_as_(game::class_kind::warrior);
    } else if (chosen == game::menu_choice::archer) {
        start_as_(game::class_kind::archer);
    }
}

auto arena_app::render(
    float delta_time
) -> void {
    auto& world = get_engine().get_world();

    day_night_.tick(delta_time, get_engine().get_renderer());
    ground_->build_some();
    if (ground_->is_built() && !ground_staffed_) {
        staff_ground_();
    }
    if (ground_->is_built() && !props_placed_) {
        place_props_();
    }
    refill_quivers_();

    if (is_player_placed_()) {
        auto& mapper      = world.system<game::control_system>().mapper();
        const auto frame  = mapper.peek_frame();
        camera_controller_.update(
            player_, frame.look_yaw_degrees, frame.look_pitch_degrees, mapper.take_zoom(),
            game::fighter_view{world, player_}.bow().is_aiming(), delta_time
        );
        mapper.aim_from(get_engine().get_camera().get_position());
        mapper.focus_on(
            world.system<game::interaction_system>().focus_of(player_, mapper.peek_frame())
        );

        // см. docs/ENGINE.md#отдача
        const float32 shake = world.system<game::impact_system>().shake_of(player_);
        if (shake > 0.0f) {
            constexpr float32 sideways_rate = 61.0f;
            constexpr float32 upward_rate   = 47.0f;
            auto& view = get_engine().get_camera();
            shake_clock_ += delta_time;
            view.set_position(
                view.get_position() +
                view.get_right() * (std::sin(shake_clock_ * sideways_rate) * shake) +
                view.get_up() * (std::cos(shake_clock_ * upward_rate) * shake)
            );
        }
    }

    if (show_colliders_) {
        auto& renderer = get_engine().get_renderer();
        renderer.draw_colliders(world);

        // см. docs/ENGINE.md#касания
        std::vector<physics::oriented_box> shown;
        world.for_each<game::hurtbox_component>(
            [&](ecs::entity part, const game::hurtbox_component& box) {
                shown.clear();
                game::hurtbox_boxes(world, part, shown);
                const color tint = box.get_zone() == game::body_zone::head ? colors::amber_8
                    : box.get_zone() == game::body_zone::shield            ? colors::blue_8
                                                                           : colors::white;
                for (const auto& placed : shown) {
                    renderer.draw_box(physics::box_placing(placed), placed.half * 2.0f, tint);
                }
            }
        );
        const auto& strikes = world.system<game::strike_system>();
        world.for_each<game::strike_component>(
            [&](ecs::entity weapon, const game::strike_component& blade) {
                if (const auto box = strikes.box_of(weapon)) {
                    renderer.draw_box(
                        physics::box_placing(*box), box->half * 2.0f,
                        blade.is_open() ? colors::red_8 : colors::purple_8
                    );
                }
            }
        );
        world.for_each<game::projectile_component>(
            [&](ecs::entity arrow, const game::projectile_component&) {
                if (const auto box = game::dealing_box(world, arrow)) {
                    renderer.draw_box(physics::box_placing(*box), box->half * 2.0f, colors::purple_8);
                }
            }
        );
        // см. docs/physics-plan.md#2-контакты
        if (const auto* grid = world.system<ecs::world_grid_system>().grid()) {
            const ecs::grid_voxels voxels{*grid};
            const auto& physics = world.system<ecs::physics_system>();
            std::vector<physics::body_contact> touching;
            world.for_each<ecs::collider_component, ecs::rigid_body_component>(
                [&](ecs::entity ent, const ecs::collider_component& col, const ecs::rigid_body_component&) {
                    physics.space().touching(&voxels, physics.body_of(ent), col.get_collides_with(), touching);
                    for (const auto& one : touching) {
                        const color tint = one.is_voxel() ? colors::amber_8 : colors::red_8;
                        for (uint32 index = 0; index < one.manifold.count; ++index) {
                            const vec3f at = one.manifold.points[index].position;
                            renderer.draw_box(at - vec3f{0.5f, 0.5f, 0.5f}, {1.0f, 1.0f, 1.0f}, tint);
                            renderer.draw_line(at, at + one.manifold.normal * 4.0f, tint);
                        }
                    }
                }
            );
        }
        world.for_each<game::brain_component>([&](ecs::entity, const game::brain_component& mind) {
            constexpr float32 mark = 3.0f;
            for (const vec3f& at : mind.get_path()) {
                renderer.draw_box(
                    at - vec3f{mark * 0.5f, 0.0f, mark * 0.5f}, {mark, mark, mark}, colors::green_8
                );
            }
        });
        if (is_player_placed_()) {
            const auto& body  = world.get<ecs::rigid_body_component>(player_);
            const auto& probe = body.get_ride_probe();
            const auto& placed = world.get<ecs::transform_component>(player_);
            const vec3f shown  = placed.get_shown_position() - placed.get_position();
            if (probe.looks_ahead) {
                renderer.draw_box(probe.ahead_corner + shown, probe.size, colors::red_8);
            }
            if (probe.looks_behind) {
                renderer.draw_box(probe.behind_corner + shown, probe.size, colors::blue_8);
            }
        }
    }

    draw_interface_();

    render_debug_hud(get_engine(), skeletons_, show_colliders_, mouse_captured_, ground_->built_share());
}

auto arena_app::load_assets() -> void {
    assets_.load_prefab("p_humanoid", asset::asset_ref{"prefabs/p_humanoid.vox"});
    assets_.load_prefab("p_skeleton", asset::asset_ref{"prefabs/p_skeleton.vox"});
    assets_.load_prefab("p_sword", asset::asset_ref{"prefabs/p_sword.vox"});
    assets_.load_prefab("p_shield", asset::asset_ref{"prefabs/p_shield.vox"});
    assets_.load_prefab("p_bow", asset::asset_ref{"prefabs/p_bow.vox"});
    assets_.load_prefab("p_arrow", asset::asset_ref{"prefabs/p_arrow.vox"});
    if (auto items = game::item_catalog::load("assets/data/items.json")) {
        items_ = std::move(*items);
    } else {
        log::warn("the item catalog is refused: {}", items.error());
    }
    for (const game::item_template& kind : items_.kinds()) {
        for (const std::string& piece : kind.prefabs) {
            assets_.load_prefab(piece, asset::asset_ref{std::format("prefabs/{}.vox", piece)});
        }
    }
    for (const prop_spot& prop : prop_spots) {
        assets_.load_prefab(std::string{prop.prefab}, asset::asset_ref{std::format("prefabs/{}.vox", prop.prefab)});
    }
    ui_shapes_.clear();
    for (const game::item_template& kind : items_.kinds()) {
        ui_shapes_.push_back(game::shape_showcase(assets_, kind.showcase));
    }
}

// см. docs/ENGINE.md#первый-тир-снаряжения
auto arena_app::place_props_() -> void {
    auto& world       = get_engine().get_world();
    const vec2f start = ground_->player_post();
    const auto node   = [&](std::string_view prefab, std::string_view name) {
        const auto made = world.create()
            .with<ecs::hierarchy_component>()
            .with<ecs::transform_component>()
            .with<ecs::spatial_component>()
            .get_entity();
        ecs::apply_node(world, made, assets_.get_entity(prefab, name), assets_.library());
        return made;
    };
    for (const prop_spot& prop : prop_spots) {
        if (prop.prefab == chest_prefab) {
            continue;
        }
        const auto made = node(prop.prefab, "root");
        const vec2f at{start.x + prop.aside, start.y + prop.ahead};
        world.system<ecs::transform_system>().modify(made).set_position({at.x, 500.0f, at.y});
        world.system<game::surface_placement_system>().place_fixture(made, at, 1.0f);
        if (!prop.child.empty()) {
            world.system<ecs::hierarchy_system>().modify(node(prop.prefab, prop.child)).set_parent(made);
        }
    }
    place_chest_();
    props_placed_ = true;
}

// см. docs/ENGINE.md#сундук
auto arena_app::place_chest_() -> void {
    auto& world = get_engine().get_world();
    if (chest_.is_valid()) {
        if (ui_chest_ == chest_) {
            show_overlay_(overlay_kind::none);
        }
        world.destroy(chest_lid_);
        world.destroy(chest_);
    }
    const auto spot = std::ranges::find(prop_spots, chest_prefab, &prop_spot::prefab);
    const auto node = [&](std::string_view name) {
        const auto made = world.create()
            .with<ecs::hierarchy_component>()
            .with<ecs::transform_component>()
            .with<ecs::spatial_component>()
            .get_entity();
        ecs::apply_node(world, made, assets_.get_entity(chest_prefab, name), assets_.library());
        return made;
    };
    const vec2f start = ground_->player_post();
    const vec2f at{start.x + spot->aside, start.y + spot->ahead};
    chest_     = node("root");
    chest_lid_ = node(spot->child);
    world.system<ecs::transform_system>().modify(chest_).set_position({at.x, 500.0f, at.y});
    world.system<game::surface_placement_system>().place_fixture(chest_, at, 1.0f);
    world.system<ecs::hierarchy_system>().modify(chest_lid_).set_parent(chest_);
    world.system<game::drop_system>().make_chest(chest_, chest_prefab);
}

auto arena_app::handle_key_press(
    plat::keyboard::keys key
) -> void {
    auto& world = get_engine().get_world();
    switch (key) {
        case plat::keyboard::keys::ESCAPE:
            if (overlay_ != overlay_kind::death && overlay_ != overlay_kind::class_choice) {
                show_overlay_(overlay_ == overlay_kind::none ? overlay_kind::menu : overlay_kind::none);
            }
            break;
        case plat::keyboard::keys::TAB:
            if (overlay_ == overlay_kind::none && is_player_placed_()) {
                ui_slots_.reset();
                show_overlay_(overlay_kind::inventory);
            } else if (overlay_ == overlay_kind::inventory) {
                show_overlay_(overlay_kind::none);
            }
            break;
        case plat::keyboard::keys::LEFT:
        case plat::keyboard::keys::A:
            ui_step_ -= overlay_ == overlay_kind::inventory ? 1 : 0;
            break;
        case plat::keyboard::keys::RIGHT:
        case plat::keyboard::keys::D:
            ui_step_ += overlay_ == overlay_kind::inventory ? 1 : 0;
            break;
        case plat::keyboard::keys::UP:
        case plat::keyboard::keys::W:
            ui_step_ -= overlay_ == overlay_kind::inventory
                ? (ui_slots_.focused() <= static_cast<int32>(game::item_slot_count) ? 1 : 4)
                : (overlay_ != overlay_kind::none ? 1 : 0);
            break;
        case plat::keyboard::keys::DOWN:
        case plat::keyboard::keys::S:
            ui_step_ += overlay_ == overlay_kind::inventory
                ? (ui_slots_.focused() <= static_cast<int32>(game::item_slot_count) ? 1 : 4)
                : (overlay_ != overlay_kind::none ? 1 : 0);
            break;
        case plat::keyboard::keys::ENTER:
        case plat::keyboard::keys::SPACE:
            ui_accept_ = overlay_ != overlay_kind::none;
            break;
        case plat::keyboard::keys::F1:
            set_mouse_captured_(!mouse_captured_);
            break;
        case plat::keyboard::keys::F2:
            show_colliders_ = !show_colliders_;
            break;
        case plat::keyboard::keys::F3:
            if (is_player_placed_()) {
                world.system<game::outfit_system>().dress_as(player_, game::fighter_view{world, player_}.cls());
            }
            break;
        case plat::keyboard::keys::F4:
            if (is_player_placed_()) {
                auto& outfit      = world.system<game::outfit_system>();
                const auto& items = outfit.catalog();
                if (!items.kinds().empty()) {
                    auto& dice = world.system<game::dice_system>().dice_for(game::dice_stream::app);
                    const auto last   = static_cast<uint32>(items.kinds().size() - 1);
                    const uint32 kind = dice.whole(0, last);
                    const auto rarity = static_cast<game::item_rarity>(dice.whole(0, 2));
                    game::item given  = items.roll(kind, rarity, dice);
                    given.count       = dice.whole(1, items.kinds()[kind].stack);
                    static_cast<void>(outfit.give(player_, given));
                }
            }
            break;
        case plat::keyboard::keys::F5:
            if (is_player_placed_()) {
                const auto& items = world.system<game::outfit_system>().catalog();
                const auto& feet  = world.get<ecs::transform_component>(player_);
                const vec3f ahead = math::rotation_matrix(feet.get_rotation()) * vec3f{0.0f, 0.0f, 1.0f};
                const auto rolled = [&] {
                    auto& dice = world.system<game::dice_system>().dice_for(game::dice_stream::app);
                    const auto last   = static_cast<uint32>(items.kinds().size() - 1);
                    const uint32 kind = dice.whole(0, last);
                    const auto rarity = static_cast<game::item_rarity>(dice.whole(0, 2));
                    game::item made   = items.roll(kind, rarity, dice);
                    made.count        = dice.whole(1, items.kinds()[kind].stack);
                    return made;
                };
                auto& drops     = world.system<game::drop_system>();
                const vec3f out = feet.get_position() + (ahead * 20.0f) + vec3f{0.0f, 18.0f, 0.0f};
                if (++drops_thrown_ % 3 == 0) {
                    static_cast<void>(drops.loot(out + (ahead * 30.0f), {.who = "debug"}, player_));
                } else {
                    static_cast<void>(drops.drop(out, rolled(), (ahead * 60.0f) + vec3f{0.0f, 60.0f, 0.0f}));
                }
            }
            break;
        case plat::keyboard::keys::F10:
            load_interface_();
            break;
        case plat::keyboard::keys::F11:
            ui_in_russian_ = !ui_in_russian_;
            load_words_();
            break;
        case plat::keyboard::keys::F12:
            if (is_player_placed_()) {
                auto& effects    = world.system<game::vfx_system>();
                const auto& feet = world.get<ecs::transform_component>(player_);
                const vec3f ahead =
                    (math::rotation_matrix(feet.get_rotation()) * vec3f{0.0f, 0.0f, 1.0f}) * 40.0f;
                if (const auto death = effects.find("death")) {
                    const auto doll = game::read_doll(world, player_);
                    const mat4f moved =
                        math::translation_matrix(feet.get_position() + ahead) * math::rotation_matrix(feet.get_rotation());
                    for (const auto& part : doll.parts) {
                        effects.shatter(*death, *part.model, moved * part.local, ahead * 0.5f);
                    }
                }
                const vec3f chest = feet.get_position() + vec3f{0.0f, 16.0f, 0.0f};
                effects.play(
                    "hit_slash",
                    {
                        .position = chest + (ahead * 0.5f), .direction = {ahead.z, 0.0f, -ahead.x},
                        .look = voxels::red[5], .against = ahead * -1.0f,
                    }
                );
                effects.play("sparks", {.position = chest + (ahead * 0.5f), .direction = ahead});
                effects.play("dust_ring", {.position = feet.get_position() + vec3f{0.0f, 2.0f, 0.0f}});
            }
            break;
        case plat::keyboard::keys::F6:
            if (ground_staffed_) {
                send_to_posts_();
            }
            if (props_placed_) {
                place_chest_();
            }
            break;
        case plat::keyboard::keys::F7:
            if (is_player_placed_()) {
                auto& combat    = world.system<game::combat_system>();
                auto& reactions = world.system<game::humanoid_reaction_system>();
                combat.restore(player_);
                static_cast<void>(reactions.revive(player_));
                for (const ecs::entity risen : skeletons_) {
                    combat.restore(risen);
                    static_cast<void>(reactions.revive(risen));
                }
                revive_allies_();
            }
            break;
        case plat::keyboard::keys::F8:
            if (is_player_placed_()) {
                skeleton_worn_ = !skeleton_worn_;
                static_cast<void>(world.system<game::humanoid_system>().wear(
                    player_, skeleton_worn_ ? "p_skeleton" : "p_humanoid"
                ));
            }
            break;
        case plat::keyboard::keys::F9: {
            auto& brains     = world.system<game::brain_system>();
            skeletons_think_ = !skeletons_think_;
            for (std::size_t index = 0; index < skeletons_.size(); ++index) {
                if (skeletons_think_) {
                    brains.grant(skeletons_[index], minds_[index]);
                } else {
                    brains.revoke(skeletons_[index]);
                }
            }
            for (std::size_t index = 0; index < allies_.size(); ++index) {
                if (skeletons_think_) {
                    brains.grant(allies_[index], ally_mind(ally_classes[index]));
                    brains.follow(allies_[index], player_);
                } else {
                    brains.revoke(allies_[index]);
                }
            }
            break;
        }
        default:
            break;
    }
}

}  // namespace vw::arena
