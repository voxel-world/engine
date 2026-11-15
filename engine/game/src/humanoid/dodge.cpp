module vw.game;

import std;
import vw.core;
import vw.world;

namespace vw::game {
namespace {

auto roll_progress(
    const dodge_tuning& tuning, float32 seconds_into_roll
) -> float32 {
    if (tuning.roll_seconds <= 0.0f) {
        return 1.0f;
    }
    const float32 u = math::clamp(seconds_into_roll / tuning.roll_seconds, 0.0f, 1.0f);
    return 1.5f * (u - u * u * u / 3.0f);
}

auto roll_turn_radians(
    const dodge_tuning& tuning, float32 seconds_into_roll
) -> float32 {
    const float32 full = 2.0f * std::numbers::pi_v<float32>;
    const float32 dive = math::radians(tuning.roll_dive_degrees);
    if (seconds_into_roll < tuning.roll_dive_seconds && tuning.roll_dive_seconds > 0.0f) {
        return dive * seconds_into_roll / tuning.roll_dive_seconds;
    }
    const float32 start = roll_progress(tuning, tuning.roll_dive_seconds);
    const float32 now   = roll_progress(tuning, seconds_into_roll);
    const float32 rest  = start < 1.0f ? (now - start) / (1.0f - start) : 1.0f;
    return dive + (full - dive) * math::clamp(rest, 0.0f, 1.0f);
}

auto roll_height_follow(
    const dodge_tuning& tuning, bool rising, float32 delta_time
) -> float32 {
    const float32 seconds =
        rising ? tuning.roll_height_rise_seconds : tuning.roll_height_fall_seconds;
    return seconds > 0.0f ? 1.0f - std::exp(-delta_time / seconds) : 1.0f;
}

auto roll_lift(
    const dodge_tuning& tuning, float32 seconds_into_roll
) -> float32 {
    const float32 span = tuning.roll_dive_seconds * 1.6f;
    if (span <= 0.0f || seconds_into_roll >= span) {
        return 0.0f;
    }
    return tuning.roll_dive_lift * std::sin(std::numbers::pi_v<float32> * seconds_into_roll / span);
}

auto dodge_travel_seconds(
    const dodge_tuning& tuning, dodge_kind kind
) -> float32 {
    switch (kind) {
        case dodge_kind::roll:
            return tuning.roll_seconds;
        case dodge_kind::dash:
            return tuning.dash_seconds;
        case dodge_kind::backstep:
            break;
    }
    return std::max(tuning.backstep_seconds, math::epsilon);
}

auto dodge_distance(
    const dodge_tuning& tuning, dodge_kind kind
) -> float32 {
    switch (kind) {
        case dodge_kind::roll:
            return tuning.roll_distance;
        case dodge_kind::dash:
            return tuning.dash_distance;
        case dodge_kind::backstep:
            break;
    }
    return tuning.backstep_distance;
}

auto dodge_total_seconds(
    const dodge_tuning& tuning, dodge_kind kind
) -> float32 {
    switch (kind) {
        case dodge_kind::roll:
            return tuning.roll_seconds + tuning.roll_recovery_seconds;
        case dodge_kind::dash:
            return tuning.dash_seconds + tuning.dash_recovery_seconds;
        case dodge_kind::backstep:
            break;
    }
    return dodge_travel_seconds(tuning, kind);
}

auto dodge_trigger(
    dodge_kind kind
) -> std::string_view {
    switch (kind) {
        case dodge_kind::roll:
            return "dodge_roll";
        case dodge_kind::dash:
            return "dodge_dash";
        case dodge_kind::backstep:
            break;
    }
    return "backstep";
}

}  // namespace

auto floor_at(
    std::span<const float32> floor, float32 position
) -> float32 {
    if (floor.empty()) {
        return 0.0f;
    }
    const float32 last = static_cast<float32>(floor.size() - 1);
    const float32 at   = math::clamp(position, 0.0f, last);
    const auto below   = static_cast<std::size_t>(at);
    if (below + 1 >= floor.size()) {
        return floor.back();
    }
    const float32 share = at - static_cast<float32>(below);
    return floor[below] + (floor[below + 1] - floor[below]) * share;
}

dodge_system::dodge_system(
    ecs::world& w
)
    : world_{&w} {}

auto dodge_system::grant(
    ecs::entity fighter, std::optional<dodge_kind> own
) -> void {
    dodge_component dodge;
    dodge.own = own;
    world_->modify(fighter).with<dodge_component>(std::move(dodge));
}

auto dodge_system::change(
    ecs::entity fighter, dodge_kind own
) -> void {
    if (auto* state = world_->registry().try_get<dodge_component>(fighter)) {
        state->own = own;
    }
}

auto dodge_system::start(
    ecs::entity fighter, dodge_kind kind, const vec3f& facing
) -> bool {
    auto* state  = world_->registry().try_get<dodge_component>(fighter);
    auto* orders = world_->try_edit<body_orders_component>(fighter);
    if (state == nullptr || orders == nullptr) {
        return false;
    }
    state->kind         = kind;
    state->facing       = kind == dodge_kind::backstep ? facing * -1.0f : facing;
    state->dodging      = true;
    state->started      = true;
    state->ended        = false;
    state->invulnerable = false;
    state->elapsed      = 0.0f;
    state->roll_height  = 0.0f;
    auto& machines      = world_->edit<ecs::animation_fsm_component>(fighter);
    machines.fire_trigger(dodge_trigger(kind));
    if (kind != dodge_kind::backstep) {
        machines.fire_trigger("dodge");
    }
    move_(*state, *orders, ecs::world::tick_seconds);
    return true;
}

auto dodge_system::move_(
    dodge_component& state, body_orders_component& orders, float32 delta_time
) -> void {
    const float32 before = state.elapsed;
    if (state.dodging) {
        auto drive = dash_drive(
            state.facing,
            dodge_distance(tuning_, state.kind),
            dodge_travel_seconds(tuning_, state.kind),
            state.elapsed,
            delta_time,
            world_->system<body_drive_system>().tuning(),
            drive_rank::dodge
        );
        if (state.kind == dodge_kind::backstep) {
            drive.facing = state.facing * -1.0f;
        }
        orders.offer_drive(drive);

        state.elapsed += delta_time;
        state.ended        = state.elapsed >= dodge_total_seconds(tuning_, state.kind);
        state.invulnerable = state.invulnerable && !state.ended;
    }

    if (state.is_rolling()) {
        const float32 angle = roll_turn_radians(tuning_, state.elapsed);
        const float32 half  = angle * 0.5f;
        const quat turn{std::sin(half), 0.0f, 0.0f, std::cos(half)};
        const vec3f pivot{0.0f, tuning_.roll_pivot_height, 0.0f};
        const vec3f swung            = pivot - turned(turn, pivot);
        const float32 ticks_in       = state.elapsed / ecs::world::tick_seconds;
        const float32 rest_on_ground = -(swung.y + floor_at(tuning_.roll_floor, ticks_in));
        const float32 target         = rest_on_ground + roll_lift(tuning_, state.elapsed);
        state.roll_height += (target - state.roll_height) *
            roll_height_follow(tuning_, target > state.roll_height, delta_time);
        orders.tumble        = turn;
        orders.tumble_offset = swung;
    } else if (state.is_dodging() && state.kind == dodge_kind::backstep) {
        const float32 rolled =
            math::clamp(before / dodge_travel_seconds(tuning_, state.kind), 0.0f, 1.0f);
        const float32 half =
            -std::numbers::pi_v<float32> * 1.5f * (rolled - rolled * rolled * rolled / 3.0f);
        const quat turn{std::sin(half), 0.0f, 0.0f, std::cos(half)};
        const vec3f pivot{0.0f, tuning_.backstep_pivot_height, 0.0f};
        const vec3f swung    = pivot - turned(turn, pivot);
        const auto steps     = static_cast<float32>(tuning_.backstep_floor.size() - 1);
        orders.tumble        = turn;
        orders.tumble_offset = swung;
        state.roll_height    = 0.0f;
        orders.lift          = -(swung.y + floor_at(tuning_.backstep_floor, rolled * steps)) +
            tuning_.backstep_hop_height * std::sin(std::numbers::pi_v<float32> * rolled);
        return;
    } else {
        state.roll_height -=
            state.roll_height * roll_height_follow(tuning_, state.roll_height < 0.0f, delta_time);
    }
    orders.lift = state.roll_height;
}

auto dodge_system::update(
    float32 delta_time
) -> void {
    auto& bodies  = world_->system<body_drive_system>();
    auto& stamina = world_->system<stamina_system>();

    world_->registry().for_each<dodge_component, body_status_component, control_component>(
        [&](ecs::entity ent,
            dodge_component& state,
            const body_status_component& body,
            const control_component& input) {
            if (world_->has<surface_placement_component>(ent)) {
                return;
            }

            if (body.frozen) {
                if (input.frame.was_pressed(command_action::dodge)) {
                    state.buffered = bodies.tuning().input_buffer_seconds;
                }
                return;
            }

            if (state.ended) {
                state.dodging = false;
                state.ended   = false;
            }
            state.started = false;

            for (const auto& event : world_->get<ecs::animation_events_component>(ent).fired) {
                if (event.layer != humanoid_locomotion_layer) {
                    continue;
                }
                if (event.name == "iframe.start" && state.dodging) {
                    state.invulnerable = true;
                } else if (event.name == "iframe.end") {
                    state.invulnerable = false;
                }
            }

            if (body.struck) {
                state.buffered     = -1.0f;
                state.dodging      = false;
                state.invulnerable = false;
            }

            const auto& frame  = input.frame;
            const auto heading = heading_of(frame);
            if (frame.was_pressed(command_action::dodge)) {
                state.buffered = bodies.tuning().input_buffer_seconds;
            }

            const auto& moving = world_->get<locomotion_component>(ent);
            const bool allowed = !state.dodging && !body.body_locked && !moving.committed &&
                moving.air == air_state::ground;
            if (state.buffered >= 0.0f && allowed && stamina.pay(ent, stamina.tuning().segment)) {
                state.buffered = -1.0f;
                ++state.count;
                state.invulnerable = false;
                const auto facing  = world_->get<ecs::transform_component>(ent).get_rotation();
                const vec3f look   = turned(facing, {0.0f, 0.0f, 1.0f});
                state.facing       = heading.moving ?
                          heading.move_dir :
                          math::normalize(vec3f{look.x, 0.0f, look.z});
                state.kind         = state.own.value_or(tuning_.dodge);
                state.dodging      = true;
                state.started      = true;
                state.elapsed      = 0.0f;
                state.roll_height  = 0.0f;
                world_->edit<ecs::animation_fsm_component>(ent).fire_trigger(
                    dodge_trigger(state.kind)
                );
                world_->edit<ecs::animation_fsm_component>(ent).fire_trigger("dodge");
            }

            age_input_buffer(state.buffered, delta_time);
            move_(state, world_->edit<body_orders_component>(ent), delta_time);
        }
    );
}

}  // namespace vw::game
