module vw.arena;

import std;

import vw.core;
import vw.asset;
import vw.ecs;
import vw.world;
import vw.game;
import vw.platform;
import vw.gfx;

namespace vw::arena {

namespace {

constexpr float32 day_length_seconds = 300.0f;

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
    day_night_.set_day_length_seconds(day_length_seconds);
    day_night_.apply(get_engine().get_renderer());

    load_assets();

    auto& world = get_engine().get_world();
    game::install_systems(world, assets_);

    load_input_bindings_();
    enable_class_keys_();
    forward_input_();
    set_mouse_captured_(true);

    const auto result = setup_world_grid(get_engine());
    generator_params_ = result.generator_params;

    player_ = world.system<game::fighter_system>().spawn();
    world.modify(player_).with(player_shadow());
    world.system<ecs::transform_system>().modify(player_).set_position({0.0f, 500.0f, 0.0f});
    world.system<game::surface_placement_system>().place(player_, {0.0f, 0.0f});
    world.system<game::control_system>().control_locally(player_);
    register_debug_panels(get_engine(), player_, camera_controller_, day_night_);

    skeleton_ = world.system<game::fighter_system>().spawn(game::skeleton_recipe);
    world.modify(skeleton_).with(player_shadow());
    world.system<ecs::transform_system>().modify(skeleton_).set_position({0.0f, 500.0f, 80.0f});
    world.system<game::surface_placement_system>().place(skeleton_, {0.0f, 80.0f});
    world.system<game::brain_system>().grant(skeleton_);

    constexpr int32 enemy_count   = 10;
    constexpr float32 spawn_range = 400.0f;

    std::mt19937 rng{std::random_device{}()};
    std::uniform_real_distribution dist{-spawn_range, spawn_range};

    enemies_.reserve(enemy_count);
    for (int32 i = 0; i < enemy_count; ++i) {
        enemies_.push_back(
            std::make_unique<dummy_enemy>(get_engine(), vec2f{dist(rng), dist(rng)})
        );
    }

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

// см. docs/ENGINE.md#класс
auto arena_app::enable_class_keys_() -> void {
    get_engine().get_world().system<game::fighter_system>().pick_class_by_keys(true);
}

auto arena_app::forward_input_() -> void {
    auto& window = get_engine().get_window();
    auto& mapper = get_engine().get_world().system<game::control_system>().mapper();

    window.sub<plat::key_press_event>([this, &mapper](const plat::key_press_event& event) -> bool {
        handle_key_press(event.key);
        note_puppet_key_(event.key, true);
        mapper.key(event.key, true);
        return true;
    });
    window.sub<plat::key_release_event>([this, &mapper](const plat::key_release_event& event) -> bool {
        note_puppet_key_(event.key, false);
        mapper.key(event.key, false);
        return false;
    });
    window.sub<plat::mouse_move_event>([this, &mapper](const plat::mouse_move_event& event) -> bool {
        if (mouse_captured_) {
            mapper.cursor_at(event.x, event.y);
        }
        return false;
    });
    window.sub<plat::mouse_press_event>([this, &mapper](const plat::mouse_press_event& event) -> bool {
        if (mouse_captured_) {
            mapper.button(event.button, true);
        }
        return false;
    });
    window.sub<plat::mouse_release_event>([&mapper](const plat::mouse_release_event& event) -> bool {
        mapper.button(event.button, false);
        return false;
    });
    window.sub<plat::mouse_scroll_event>([&mapper](const plat::mouse_scroll_event& event) -> bool {
        mapper.scroll(static_cast<float32>(event.offset_y));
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

// см. docs/ENGINE.md#слои-бойца
auto arena_app::note_puppet_key_(
    plat::keyboard::keys key, bool down
) -> void {
    using plat::keyboard::keys;

    const auto act = [&](game::input_action action) {
        const auto bit = game::action_bit(action);
        if (down && (puppet_frame_.held & bit) == 0) {
            puppet_frame_.pressed |= bit;
        }
        if (!down && (puppet_frame_.held & bit) != 0) {
            puppet_frame_.released |= bit;
        }
        puppet_frame_.held = down ? (puppet_frame_.held | bit) : (puppet_frame_.held & ~bit);
    };
    const float32 push = down ? 1.0f : 0.0f;

    switch (key) {
        case keys::UP:
            puppet_frame_.move_forward = push;
            break;
        case keys::DOWN:
            puppet_frame_.move_forward = -push;
            break;
        case keys::RIGHT:
            puppet_frame_.move_right = push;
            break;
        case keys::LEFT:
            puppet_frame_.move_right = -push;
            break;
        case keys::J:
            act(game::input_action::attack);
            break;
        case keys::K:
            act(game::input_action::block);
            break;
        case keys::H:
            act(game::input_action::ability_1);
            break;
        default:
            break;
    }
}

auto arena_app::drive_puppet_() -> void {
    auto& world = get_engine().get_world();
    if (skeleton_thinks_ || world.system<game::surface_placement_system>().is_waiting(skeleton_) ||
        !is_player_placed_()) {
        return;
    }

    const vec3f at     = world.get<ecs::transform_component>(skeleton_).get_position();
    const vec3f target = world.get<ecs::transform_component>(player_).get_position();
    puppet_frame_.look_yaw_degrees = math::degrees(std::atan2(target.x - at.x, target.z - at.z));

    world.system<game::control_system>().submit(skeleton_, puppet_frame_);
    puppet_frame_.pressed  = 0;
    puppet_frame_.released = 0;
}

auto arena_app::is_player_placed_() const -> bool {
    return !get_engine().get_world().system<game::surface_placement_system>().is_waiting(player_);
}

auto arena_app::render(
    float delta_time
) -> void {
    auto& world = get_engine().get_world();

    day_night_.tick(delta_time, get_engine().get_renderer());
    drive_puppet_();

    if (is_player_placed_()) {
        const auto& frame = world.get<game::control_component>(player_).get_frame();
        camera_controller_.update(
            player_, frame.look_yaw_degrees, frame.look_pitch_degrees, frame.zoom_delta,
            game::fighter_view{world, player_}.bow().is_aiming(), delta_time
        );
        world.system<game::control_system>().aim_from(
            player_, get_engine().get_camera().get_position()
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
        std::vector<game::oriented_box> shown;
        world.for_each<game::hurtbox_component>(
            [&](ecs::entity part, const game::hurtbox_component& box) {
                shown.clear();
                game::hurtbox_boxes(world, part, shown);
                const color tint = box.get_zone() == game::body_zone::head ? colors::amber_8
                    : box.get_zone() == game::body_zone::shield            ? colors::blue_8
                                                                           : colors::white;
                for (const auto& placed : shown) {
                    renderer.draw_box(game::box_placing(placed), placed.half * 2.0f, tint);
                }
            }
        );
        const auto& strikes = world.system<game::strike_system>();
        world.for_each<game::strike_component>(
            [&](ecs::entity weapon, const game::strike_component& blade) {
                if (const auto box = strikes.box_of(weapon)) {
                    renderer.draw_box(
                        game::box_placing(*box), box->half * 2.0f,
                        blade.is_open() ? colors::red_8 : colors::purple_8
                    );
                }
            }
        );
        world.for_each<game::projectile_component>(
            [&](ecs::entity arrow, const game::projectile_component&) {
                if (const auto box = game::dealing_box(world, arrow)) {
                    renderer.draw_box(game::box_placing(*box), box->half * 2.0f, colors::purple_8);
                }
            }
        );
        if (is_player_placed_()) {
            const auto& body  = world.get<ecs::rigid_body_component>(player_);
            const auto& probe = body.get_ride_probe();
            const vec3f shown = world.get<ecs::transform_component>(player_).get_shown_offset();
            if (probe.looks_ahead) {
                renderer.draw_box(probe.ahead_corner + shown, probe.size, colors::red_8);
            }
            if (probe.looks_behind) {
                renderer.draw_box(probe.behind_corner + shown, probe.size, colors::blue_8);
            }
        }
    }

    render_debug_hud(get_engine(), player_, skeleton_, show_colliders_, mouse_captured_);
}

auto arena_app::load_assets() -> void {
    assets_.load_prefab("p_humanoid", asset::asset_ref{"prefabs/p_humanoid.vox"});
    assets_.load_prefab("p_skeleton", asset::asset_ref{"prefabs/p_skeleton.vox"});
    assets_.load_prefab("p_sword", asset::asset_ref{"prefabs/p_sword.vox"});
    assets_.load_prefab("p_shield", asset::asset_ref{"prefabs/p_shield.vox"});
    assets_.load_prefab("p_bow", asset::asset_ref{"prefabs/p_bow.vox"});
    assets_.load_prefab("p_arrow", asset::asset_ref{"prefabs/p_arrow.vox"});
}

auto arena_app::handle_key_press(
    plat::keyboard::keys key
) -> void {
    switch (key) {
        case plat::keyboard::keys::ESCAPE:
            get_engine().shutdown();
            break;
        case plat::keyboard::keys::F3:
            if (is_player_placed_()) {
                get_engine()
                    .get_world()
                    .system<ecs::physics_system>()
                    .modify(player_)
                    .add_external_impulse({0.0f, 0.0f, 500.0f});
            }
            break;
        case plat::keyboard::keys::F1:
            set_mouse_captured_(!mouse_captured_);
            break;
        case plat::keyboard::keys::F4:
        case plat::keyboard::keys::F5:
        case plat::keyboard::keys::F6:
        case plat::keyboard::keys::F7:
            if (is_player_placed_()) {
                auto& reactions = get_engine().get_world().system<game::humanoid_reaction_system>();
                auto& shields   = get_engine().get_world().system<game::shield_moves_system>();
                if (key == plat::keyboard::keys::F4) {
                    if (!shields.take_hit(player_)) {
                        static_cast<void>(reactions.take_hit(player_));
                    }
                } else if (key == plat::keyboard::keys::F5) {
                    static_cast<void>(shields.break_guard(player_));
                } else if (key == plat::keyboard::keys::F6) {
                    const auto& world   = get_engine().get_world();
                    const auto velocity = world.get<ecs::rigid_body_component>(player_).get_velocity();
                    const auto& placed  = world.get<ecs::transform_component>(player_).get_world_matrix();
                    const vec3f ahead   = (placed * vec3f{0.0f, 0.0f, 1.0f}) - (placed * vec3f{0.0f, 0.0f, 0.0f});
                    const bool onward   = (velocity.x * ahead.x) + (velocity.z * ahead.z) > 20.0f;
                    static_cast<void>(reactions.die(
                        player_, onward ? game::death_fall::forward : game::death_fall::backward
                    ));
                } else {
                    auto& combat = get_engine().get_world().system<game::combat_system>();
                    for (const ecs::entity risen : {player_, skeleton_}) {
                        combat.restore(risen);
                        static_cast<void>(reactions.revive(risen));
                    }
                }
            }
            break;
        case plat::keyboard::keys::F2:
            show_colliders_ = !show_colliders_;
            break;
        case plat::keyboard::keys::F9: {
            auto& brains     = get_engine().get_world().system<game::brain_system>();
            skeleton_thinks_ = !skeleton_thinks_;
            if (skeleton_thinks_) {
                brains.grant(skeleton_);
            } else {
                brains.revoke(skeleton_);
            }
            break;
        }
        case plat::keyboard::keys::F8:
            if (is_player_placed_()) {
                skeleton_worn_ = !skeleton_worn_;
                static_cast<void>(get_engine().get_world().system<game::humanoid_system>().wear(
                    player_, skeleton_worn_ ? "p_skeleton" : "p_humanoid"
                ));
            }
            break;
        default:
            break;
    }
}

}  // namespace vw::arena
