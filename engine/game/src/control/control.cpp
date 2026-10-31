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
    if (local_ != ent && local_.is_valid() && world_->has<ecs::world_view_component>(local_)) {
        world_->modify(local_).without<ecs::world_view_component>();
    }
    local_ = ent;
    if (!ent.is_valid()) {
        return;
    }
    if (!world_->has<control_component>(ent)) {
        world_->modify(ent).with<control_component>();
    }
    if (!world_->has<ecs::world_view_component>(ent)) {
        world_->modify(ent).with<ecs::world_view_component>();
    }
}

auto control_system::locally_controlled() const -> ecs::entity {
    return local_;
}

auto control_system::submit(
    ecs::entity ent, const input_frame& frame
) -> void {
    if (auto* input = world_->registry().try_get<control_component>(ent)) {
        input->incoming.push_back(frame);
    }
}

auto control_system::look_sample_(
    std::size_t back
) const -> const look_sample& {
    return looks_[(look_next_ + looks_.size() - 1 - back) % looks_.size()];
}

// см. docs/architecture/app-loop.md#цикл-приложений
auto control_system::note_look_() -> void {
    const float64 now = world_->elapsed_seconds();
    if (now > look_framed_seconds_) {
        look_frame_seconds_  = look_framed_seconds_;
        look_framed_seconds_ = now;
    }
    const input_frame frame = mapper_.peek_frame();
    const auto push         = [&](const look_sample& sample) {
        looks_[look_next_] = sample;
        look_next_         = (look_next_ + 1) % looks_.size();
        look_count_        = std::min(look_count_ + 1, looks_.size());
    };
    if (look_count_ == 0) {
        push({.seconds = now, .yaw = frame.look_yaw_degrees, .pitch = frame.look_pitch_degrees});
        look_changed_seconds_ = now;
        return;
    }
    look_sample& last = looks_[(look_next_ + looks_.size() - 1) % looks_.size()];
    if (frame.look_yaw_degrees == last.yaw && frame.look_pitch_degrees == last.pitch) {
        return;
    }
    if (now <= look_changed_seconds_) {
        last.yaw   = frame.look_yaw_degrees;
        last.pitch = frame.look_pitch_degrees;
        return;
    }
    const auto since      = static_cast<float32>(now - look_changed_seconds_);
    look_changed_seconds_ = now;
    float64 stamp         = now;
    if (since > look_still_seconds) {
        push(
            {.seconds = now - static_cast<float64>(look_report_),
             .yaw     = last.yaw,
             .pitch   = last.pitch}
        );
    } else {
        look_report_ =
            std::clamp((look_report_ * 0.9f) + (since * 0.1f), 0.001f, look_delay_most_seconds);
        stamp =
            std::clamp(last.seconds + static_cast<float64>(look_report_), look_frame_seconds_, now);
    }
    push({.seconds = stamp, .yaw = frame.look_yaw_degrees, .pitch = frame.look_pitch_degrees});
}

auto control_system::look_at_(
    float64 seconds
) const -> look_sample {
    const float64 wanted =
        seconds - static_cast<float64>(std::min(look_report_ * 1.25f, look_delay_most_seconds));
    for (std::size_t back = 0; back < look_count_; ++back) {
        const look_sample& older = look_sample_(back);
        if (older.seconds > wanted) {
            continue;
        }
        if (back == 0) {
            return older;
        }
        const look_sample& newer = look_sample_(back - 1);
        const auto share =
            static_cast<float32>((wanted - older.seconds) / (newer.seconds - older.seconds));
        return {
            .seconds = wanted,
            .yaw     = older.yaw + ((newer.yaw - older.yaw) * share),
            .pitch   = older.pitch + ((newer.pitch - older.pitch) * share),
        };
    }
    return look_count_ > 0 ? look_sample_(look_count_ - 1) : look_sample{};
}

auto control_system::show(
    float32
) -> void {
    note_look_();
}

auto control_system::shown_look_yaw_degrees() const -> float32 {
    if (!ticked_) {
        return mapper_.peek_frame().look_yaw_degrees;
    }
    return prior_tick_look_.yaw + ((tick_look_.yaw - prior_tick_look_.yaw) * world_->into_tick());
}

auto control_system::shown_look_pitch_degrees() const -> float32 {
    if (!ticked_) {
        return mapper_.peek_frame().look_pitch_degrees;
    }
    return prior_tick_look_.pitch +
        ((tick_look_.pitch - prior_tick_look_.pitch) * world_->into_tick());
}

// см. docs/architecture/game-controls.md#ввод-движение-и-камера
auto control_system::update(
    float32
) -> void {
    const uint64 tick = world_->tick_count();
    note_look_();
    input_frame local = mapper_.take_frame();
    local.tick        = tick;
    // см. docs/architecture/app-loop.md#цикл-приложений
    const look_sample look =
        look_at_(world_->elapsed_seconds() - static_cast<float64>(world_->tick_lag_seconds()));
    local.look_yaw_degrees   = look.yaw;
    local.look_pitch_degrees = look.pitch;
    prior_tick_look_         = ticked_ ? tick_look_ : look;
    tick_look_               = look;
    ticked_                  = true;
    submit(local_, local);

    world_->registry().for_each<control_component>([tick](ecs::entity, control_component& input) {
        auto& frame                = input.frame;
        auto& queue                = input.incoming;
        input_action_mask pressed  = 0;
        input_action_mask released = 0;
        std::size_t kept           = 0;
        for (std::size_t i = 0; i < queue.size(); ++i) {
            if (queue[i].tick > tick) {
                queue[kept++] = queue[i];
                continue;
            }
            pressed |= queue[i].pressed;
            released |= queue[i].released;
            frame = queue[i];
        }
        queue.resize(kept);
        frame.tick     = tick;
        frame.pressed  = pressed;
        frame.released = released;

        for (std::size_t i = 0; i < input_action_count; ++i) {
            const auto action = static_cast<input_action>(i);
            auto& ticks       = input.held_ticks[i];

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
