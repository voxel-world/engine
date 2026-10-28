module vw.game;

import std;
import vw.core;
import vw.ecs;
import vw.world;

namespace vw::game {

control_system::control_system(
    ecs::world& w
)
    : world_{&w} {}

auto control_system::mapper() -> input_mapper& {
    return mapper_;
}

auto control_system::control_locally(
    ecs::entity ent
) -> void {
    local_ = ent;
    if (ent.is_valid() && !world_->has<control_component>(ent)) {
        world_->modify(ent).with<control_component>();
    }
}

auto control_system::locally_controlled() const -> ecs::entity {
    return local_;
}

auto control_system::submit(
    ecs::entity ent, const input_frame& frame
) -> void {
    if (auto* input = world_->try_get<control_component>(ent)) {
        input->incoming_.push_back(frame);
    }
}

// см. docs/ENGINE.md#взгляд-на-момент-тика
auto control_system::look_at_tick_(
    input_frame& frame
) -> void {
    const float64 now = world_->elapsed_seconds();
    if (now != latest_.seconds) {
        earlier_ = latest_;
        latest_  = {.seconds = now, .yaw = frame.look_yaw_degrees, .pitch = frame.look_pitch_degrees};
    }
    const float64 span = latest_.seconds - earlier_.seconds;
    if (earlier_.seconds < 0.0 || span <= 0.0) {
        return;
    }
    const float64 moment = now - static_cast<float64>(world_->tick_lag_seconds());
    const auto share     = static_cast<float32>(std::clamp((moment - earlier_.seconds) / span, 0.0, 1.0));
    frame.look_yaw_degrees   = earlier_.yaw + ((latest_.yaw - earlier_.yaw) * share);
    frame.look_pitch_degrees = earlier_.pitch + ((latest_.pitch - earlier_.pitch) * share);
}

auto control_system::show(
    float32 frame_seconds
) -> void {
    turn_shown_(frame_seconds);
}

// см. docs/ENGINE.md#доворот-к-взгляду
auto control_system::turn_shown_(
    float32 frame_seconds
) -> void {
    const auto* controller = world_->try_get<ecs::character_controller_component>(local_);
    if (controller == nullptr || !world_->has<ecs::transform_component>(local_)) {
        turn_weight_ = 0.0f;
        return;
    }
    const vec3f facing   = controller->get_facing_direction();
    const float32 planar = math::length(vec3f{facing.x, 0.0f, facing.z});
    const auto faces     = [&](float32 offset) {
        const float32 yaw = math::radians(tick_look_ + offset);
        return planar > math::epsilon &&
            math::dot(vec3f{facing.x, 0.0f, facing.z} / planar, vec3f{std::sin(yaw), 0.0f, std::cos(yaw)}) >
            0.9999f;
    };
    const bool striding  = faces(tick_stride_);
    const float32 offset = striding ? tick_stride_ : 0.0f;
    const bool follows   = controller->get_turn_degrees_per_second() > 0.0f && (striding || faces(0.0f));
    const float32 behind = behind_degrees_();
    if (!follows || behind > turn_shown_none_degrees) {
        turn_locked_ = false;
    } else if (behind < turn_shown_full_degrees && last_behind_degrees_ < turn_shown_full_degrees) {
        turn_locked_ = true;
    }
    const float32 fade = frame_seconds / turn_shown_fade_seconds;
    turn_weight_ = turn_locked_ ? std::min(turn_weight_ + fade, 1.0f) : std::max(turn_weight_ - fade, 0.0f);
    if (turn_weight_ <= 0.0f) {
        return;
    }

    const mat4f& shown = world_->get<ecs::transform_component>(local_).get_shown_matrix();
    const vec3f facing_shown = (shown * vec3f{0.0f, 0.0f, 1.0f}) - (shown * vec3f{0.0f, 0.0f, 0.0f});
    const float32 apart      = std::remainder(
        mapper_.peek_frame().look_yaw_degrees + offset - math::degrees(std::atan2(facing_shown.x, facing_shown.z)), 360.0f
    );
    const float32 turn = math::radians(apart) * turn_weight_;

    std::array<ecs::entity, 2> planted{};
    std::size_t kept = 0;
    const auto* body = world_->try_get<humanoid_component>(local_);
    const auto* wish = world_->try_get<ecs::movement_intent_component>(local_);
    if (body != nullptr && wish != nullptr) {
        const vec3f wanted = wish->get_wish_velocity();
        if (math::length(vec3f{wanted.x, 0.0f, wanted.z}) <= math::epsilon) {
            planted = {body->get_foot_left(), body->get_foot_right()};
            kept    = planted.size();
        }
    }
    world_->system<ecs::transform_system>().turn_shown(
        local_, turn, std::span<const ecs::entity>{planted.data(), kept}
    );
}

auto control_system::behind_degrees_() const -> float32 {
    const auto* placed     = world_->try_get<ecs::transform_component>(local_);
    const auto* controller = world_->try_get<ecs::character_controller_component>(local_);
    if (placed == nullptr || controller == nullptr) {
        return 0.0f;
    }
    const vec3f ahead  = math::rotation_matrix(placed->get_rotation()) * vec3f{0.0f, 0.0f, 1.0f};
    const vec3f facing = controller->get_facing_direction();
    return std::abs(std::remainder(
        math::degrees(std::atan2(facing.x, facing.z)) - math::degrees(std::atan2(ahead.x, ahead.z)), 360.0f
    ));
}

// см. docs/ENGINE.md#кадр-ввода
auto control_system::update(float32) -> void {
    const uint64 tick = world_->tick_count();
    input_frame local = mapper_.take_frame();
    local.tick        = tick;
    look_at_tick_(local);
    last_behind_degrees_ = behind_degrees_();
    tick_look_           = local.look_yaw_degrees;
    tick_stride_         = std::abs(local.move_forward) + std::abs(local.move_right) > math::epsilon
                ? math::degrees(std::atan2(local.move_right, local.move_forward))
                : 0.0f;
    submit(local_, local);

    world_->for_each<control_component>([tick](ecs::entity, control_component& input) {
        auto& frame                = input.frame_;
        auto& queue                = input.incoming_;
        input_action_mask pressed  = 0;
        input_action_mask released = 0;
        std::size_t kept           = 0;
        for (std::size_t i = 0; i < queue.size(); ++i) {
            if (queue[i].tick > tick) {
                queue[kept++] = queue[i];
                continue;
            }
            pressed  |= queue[i].pressed;
            released |= queue[i].released;
            frame     = queue[i];
        }
        queue.resize(kept);
        frame.tick     = tick;
        frame.pressed  = pressed;
        frame.released = released;

        for (std::size_t i = 0; i < input_action_count; ++i) {
            const auto action = static_cast<input_action>(i);
            auto& ticks       = input.hold_ticks_[i];

            if (frame.was_pressed(action)) {
                ticks = 0;
            } else if (frame.is_held(action)) {
                ++ticks;
            } else if (!frame.was_released(action)) {
                ticks = 0;
            }
        }
    });
}

}  // namespace vw::game
