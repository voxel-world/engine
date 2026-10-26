module vw.game;

import std;
import vw.core;
import vw.ecs;
import vw.world;

namespace vw::game {
namespace {

auto roll_progress(const dodge_tuning& tuning, float32 seconds_into_roll) -> float32 {
    if (tuning.roll_seconds <= 0.0f) {
        return 1.0f;
    }
    const float32 u = math::clamp(seconds_into_roll / tuning.roll_seconds, 0.0f, 1.0f);
    return 1.5f * (u - u * u * u / 3.0f);
}

auto roll_turn_radians(const dodge_tuning& tuning, float32 seconds_into_roll) -> float32 {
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

auto roll_height_follow(const dodge_tuning& tuning, bool rising, float32 delta_time) -> float32 {
    const float32 seconds = rising ? tuning.roll_height_rise_seconds : tuning.roll_height_fall_seconds;
    return seconds > 0.0f ? 1.0f - std::exp(-delta_time / seconds) : 1.0f;
}

auto roll_lift(const dodge_tuning& tuning, float32 seconds_into_roll) -> float32 {
    const float32 span = tuning.roll_dive_seconds * 1.6f;
    if (span <= 0.0f || seconds_into_roll >= span) {
        return 0.0f;
    }
    return tuning.roll_dive_lift * std::sin(std::numbers::pi_v<float32> * seconds_into_roll / span);
}

auto dodge_travel_seconds(const dodge_tuning& tuning, dodge_kind kind) -> float32 {
    return kind == dodge_kind::roll ? tuning.roll_seconds : tuning.dash_seconds;
}

auto dodge_total_seconds(const dodge_tuning& tuning, dodge_kind kind) -> float32 {
    return kind == dodge_kind::roll ? tuning.roll_seconds + tuning.roll_recovery_seconds
                                    : tuning.dash_seconds + tuning.dash_recovery_seconds;
}

auto dodge_speed(const dodge_tuning& tuning, dodge_kind kind, float32 seconds_into_dodge)
    -> float32 {
    const float32 seconds  = dodge_travel_seconds(tuning, kind);
    const float32 distance = kind == dodge_kind::roll ? tuning.roll_distance : tuning.dash_distance;
    if (seconds <= 0.0f) {
        return 0.0f;
    }
    const float32 u = seconds_into_dodge / seconds;
    if (u < 0.0f || u >= 1.0f) {
        return 0.0f;
    }
    return 1.5f * distance / seconds * (1.0f - u * u);
}

auto dodge_trigger(dodge_kind kind) -> std::string_view {
    return kind == dodge_kind::roll ? "dodge_roll" : "dodge_dash";
}

}  // namespace

auto floor_at(std::span<const float32> floor, float32 position) -> float32 {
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
    dodge.own_     = own;
    dodge.stamina_ = tuning_.most_stamina();
    world_->modify(fighter).with<dodge_component>(std::move(dodge));
}

// см. docs/ENGINE.md#числа-из-вещей
auto dodge_system::change(
    ecs::entity fighter, dodge_kind own, bool barred
) -> void {
    if (auto* state = world_->try_get<dodge_component>(fighter)) {
        state->own_    = own;
        state->barred_ = barred;
    }
}

// см. docs/ENGINE.md#выносливость
auto dodge_system::drain(
    ecs::entity fighter, float32 amount
) -> bool {
    auto* state = world_->try_get<dodge_component>(fighter);
    if (state == nullptr || state->barred_ || state->stamina_ <= 0.0f) {
        return false;
    }
    state->stamina_   = std::max(state->stamina_ - amount, 0.0f);
    state->rest_left_ = tuning_.stamina_regen_delay;
    return true;
}

// см. docs/ENGINE.md#слои-бойца
auto dodge_system::update(
    float32 delta_time
) -> void {
    auto& machines = world_->system<ecs::animation_fsm_system>();
    auto& bodies   = world_->system<humanoid_system>();

    world_->for_each<dodge_component, humanoid_component, control_component>(
        [&](ecs::entity ent, dodge_component& state, humanoid_component& body,
            const control_component& input) {
            if (world_->has<surface_placement_component>(ent)) {
                return;
            }

            if (body.is_frozen()) {
                if (input.get_frame().was_pressed(input_action::dodge)) {
                    state.buffered_ = bodies.tuning().input_buffer_seconds;
                }
                return;
            }

            if (state.ended_) {
                state.dodging_ = false;
                state.ended_   = false;
            }
            state.started_ = false;

            for (const auto& event :
                 world_->get<ecs::animation_player_component>(ent).get_fired_events()) {
                if (event.layer != humanoid_locomotion_layer) {
                    continue;
                }
                if (event.name == "iframe.start" && state.dodging_) {
                    state.invulnerable_ = true;
                } else if (event.name == "iframe.end") {
                    state.invulnerable_ = false;
                }
            }

            if (body.is_struck()) {
                state.buffered_     = -1.0f;
                state.dodging_      = false;
                state.invulnerable_ = false;
            }

            const auto& frame  = input.get_frame();
            const auto heading = heading_of(frame);
            if (frame.was_pressed(input_action::dodge)) {
                state.buffered_ = bodies.tuning().input_buffer_seconds;
            }

            const bool rested  = state.stamina_ >= tuning_.stamina_segment;
            const bool allowed = !state.dodging_ && !body.is_body_locked() && !body.is_committed() &&
                body.get_air_state() == air_state::ground && rested && !state.barred_;
            if (state.buffered_ >= 0.0f && allowed) {
                state.buffered_  = -1.0f;
                state.stamina_  -= tuning_.stamina_segment;
                state.rest_left_ = tuning_.stamina_regen_delay;
                ++state.count_;
                state.invulnerable_ = false;
                const auto facing = world_->get<ecs::transform_component>(ent).get_rotation();
                const vec3f look  = turned(facing, {0.0f, 0.0f, 1.0f});
                state.facing_ =
                    heading.moving ? heading.move_dir : math::normalize(vec3f{look.x, 0.0f, look.z});
                state.kind_        = state.own_.value_or(tuning_.dodge);
                state.dodging_     = true;
                state.started_     = true;
                state.elapsed_     = 0.0f;
                state.roll_height_ = 0.0f;
                machines.modify(ent).fire_trigger(dodge_trigger(state.kind_));
                machines.modify(ent).fire_trigger("dodge");
            }

            auto& orders = body.orders();
            if (state.dodging_) {
                const float32 move_speed =
                    world_->get<ecs::character_controller_component>(ent).get_move_speed();
                const float32 speed =
                    dodge_speed(tuning_, state.kind_, state.elapsed_ + delta_time * 0.5f);
                orders.drive = body_drive{
                    .move_input              = state.facing_ * (speed / move_speed),
                    .acceleration_seconds    = 0.0f,
                    .deceleration_seconds    = 0.0f,
                    .turn_degrees_per_second = bodies.tuning().attack_turn_degrees_per_second,
                    .facing                  = state.facing_,
                };

                state.elapsed_ += delta_time;
                state.ended_        = state.elapsed_ >= dodge_total_seconds(tuning_, state.kind_);
                state.invulnerable_ = state.invulnerable_ && !state.ended_;
            }

            // см. docs/ENGINE.md#выносливость
            const float32 most = tuning_.most_stamina();
            if (state.rest_left_ > 0.0f) {
                state.rest_left_ = std::max(state.rest_left_ - delta_time, 0.0f);
            } else {
                state.stamina_ += tuning_.stamina_regen * delta_time;
            }
            state.stamina_ = std::clamp(state.stamina_, 0.0f, most);

            age_input_buffer(state.buffered_, delta_time);

            if (state.is_rolling()) {
                const float32 angle = roll_turn_radians(tuning_, state.elapsed_);
                const float32 half  = angle * 0.5f;
                const quat turn{std::sin(half), 0.0f, 0.0f, std::cos(half)};
                const vec3f pivot{0.0f, tuning_.roll_pivot_height, 0.0f};
                const vec3f swung = pivot - turned(turn, pivot);
                const float32 ticks_in = state.elapsed_ / ecs::world::tick_seconds;
                const float32 rest_on_ground = -(swung.y + floor_at(tuning_.roll_floor, ticks_in));
                const float32 target = rest_on_ground + roll_lift(tuning_, state.elapsed_);
                state.roll_height_ += (target - state.roll_height_) *
                    roll_height_follow(tuning_, target > state.roll_height_, delta_time);
                orders.tumble        = turn;
                orders.tumble_offset = swung;
            } else {
                state.roll_height_ -= state.roll_height_ *
                    roll_height_follow(tuning_, state.roll_height_ < 0.0f, delta_time);
            }
            orders.lift = state.roll_height_;
        }
    );
}

}  // namespace vw::game
