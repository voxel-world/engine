module vw.game;

import std;
import vw.core;
import vw.ecs;
import vw.world;

namespace vw::game {
namespace {

auto flat_distance(const vec3f& from, const vec3f& to) -> float32 {
    const float32 x = to.x - from.x;
    const float32 z = to.z - from.z;
    return std::sqrt((x * x) + (z * z));
}

}  // namespace

brain_system::brain_system(
    ecs::world& w
)
    : world_{&w} {}

auto brain_system::grant(
    ecs::entity fighter, const brain_profile& profile
) -> void {
    if (!world_->has<control_component>(fighter)) {
        return;
    }
    brain_component mind;
    mind.profile_ = profile;
    world_->modify(fighter).with(std::move(mind));
}

auto brain_system::revoke(
    ecs::entity fighter
) -> void {
    const auto* mind = world_->try_get<brain_component>(fighter);
    if (mind == nullptr) {
        return;
    }
    input_frame rest;
    rest.look_yaw_degrees = mind->look_yaw_degrees_;
    rest.released         = mind->held_;
    world_->modify(fighter).without<brain_component>();
    world_->system<control_system>().submit(fighter, rest);
}

auto brain_system::place_of_(
    ecs::entity fighter
) const -> const seen_fighter* {
    const auto found = std::ranges::find(seen_, fighter, &seen_fighter::fighter);
    return found != seen_.end() ? &*found : nullptr;
}

// см. docs/ENGINE.md#мозг
auto brain_system::sense_(
    ecs::entity ent, brain_component& mind
) const -> void {
    const auto* self = place_of_(ent);
    if (self == nullptr) {
        mind.target_ = ecs::invalid_entity;
        return;
    }

    if (const auto* kept = place_of_(mind.target_);
        kept != nullptr &&
        flat_distance(self->position, kept->position) <= mind.profile_.forget_range) {
        return;
    }

    mind.target_    = ecs::invalid_entity;
    float32 nearest = mind.profile_.sight_range;
    for (const auto& other : seen_) {
        if (other.side == self->side) {
            continue;
        }
        const float32 away = flat_distance(self->position, other.position);
        if (away <= nearest) {
            nearest      = away;
            mind.target_ = other.fighter;
        }
    }
}

auto brain_system::decide_melee_(
    ecs::entity ent, brain_component& mind, float32 delta_time
) const -> brain_wish {
    brain_wish wish;
    const auto* self   = place_of_(ent);
    const auto* target = place_of_(mind.target_);
    if (self == nullptr || target == nullptr) {
        mind.state_      = brain_state::idle;
        mind.guard_left_ = 0.0f;
        mind.guard_owed_ = false;
        mind.combo_owed_ = false;
        return wish;
    }

    const auto& profile = mind.profile_;
    const float32 away  = flat_distance(self->position, target->position);
    if (away > math::epsilon) {
        wish.face = target->position - self->position;
    }

    const auto* sword   = world_->try_get<sword_moves_component>(ent);
    const bool swinging = sword != nullptr && sword->is_swinging();

    if (mind.guard_left_ > 0.0f) {
        mind.guard_left_ -= delta_time;
        mind.state_ = brain_state::guarding;
        wish.guard  = true;
        return wish;
    }
    const bool closing = mind.state_ != brain_state::striking && mind.state_ != brain_state::guarding;
    const float32 near = closing ? profile.strike_range : std::max(profile.reach_range, profile.strike_range);
    mind.wait_left_    = std::max(mind.wait_left_ - delta_time, 0.0f);
    if (away > near && !swinging) {
        mind.state_ = brain_state::chasing;
        wish.go_to  = target->position;
        return wish;
    }

    if (closing) {
        mind.wait_left_ = std::max(mind.wait_left_, profile.first_strike_seconds);
    }
    mind.state_ = brain_state::striking;
    if (swinging) {
        if (mind.combo_owed_ && sword->can_cancel()) {
            mind.combo_owed_ = false;
            wish.strike      = true;
        }
        return wish;
    }
    mind.combo_owed_ = false;
    if (mind.guard_owed_) {
        mind.guard_owed_ = false;
        mind.guard_left_ = profile.guard_seconds;
        mind.state_      = brain_state::guarding;
        wish.guard       = true;
        return wish;
    }

    if (mind.wait_left_ <= 0.0f && !world_->get<humanoid_component>(ent).is_body_locked()) {
        ++mind.strikes_;
        wish.heavy       = profile.heavy_every > 0 && mind.strikes_ % profile.heavy_every == 0;
        wish.strike      = !wish.heavy;
        if (wish.strike) {
            ++mind.plain_strikes_;
            mind.combo_owed_ = profile.combo_every > 0 && mind.plain_strikes_ % profile.combo_every == 0;
        }
        mind.wait_left_  = profile.strike_pause_seconds;
        mind.guard_owed_ = profile.guard_every > 0 && mind.strikes_ % profile.guard_every == 0;
    }
    return wish;
}

// см. docs/ENGINE.md#мозг
auto brain_system::steer_(
    ecs::entity, brain_component& mind, const brain_wish& wish
) const -> input_frame {
    input_frame frame;
    if (wish.face) {
        mind.look_yaw_degrees_ = math::degrees(std::atan2(wish.face->x, wish.face->z));
    }
    frame.look_yaw_degrees = mind.look_yaw_degrees_;
    frame.move_forward     = wish.go_to ? 1.0f : 0.0f;

    input_action_mask held = 0;
    if (wish.guard) {
        held |= action_bit(input_action::block);
    }
    if (wish.strike) {
        held |= action_bit(input_action::attack);
    }
    if (wish.heavy) {
        held |= action_bit(input_action::ability_1);
    }
    frame.held     = held;
    frame.pressed  = held & ~mind.held_;
    frame.released = mind.held_ & ~held;
    mind.held_     = held;
    return frame;
}

auto brain_system::update(
    float32 delta_time
) -> void {
    seen_.clear();
    world_->for_each<faction_component, humanoid_component, ecs::transform_component>(
        [&](ecs::entity ent, const faction_component& side, const humanoid_component& body,
            const ecs::transform_component& placed) {
            if (!body.is_dead() && !world_->has<surface_placement_component>(ent)) {
                seen_.push_back({ent, placed.get_position(), std::to_underlying(side.get_faction())});
            }
        }
    );

    frames_.clear();
    world_->for_each<brain_component, control_component>(
        [&](ecs::entity ent, brain_component& mind, const control_component&) {
            if (world_->has<surface_placement_component>(ent)) {
                return;
            }
            sense_(ent, mind);
            brain_wish wish;
            switch (mind.profile_.behavior) {
                case brain_behavior::melee:
                    wish = decide_melee_(ent, mind, delta_time);
                    break;
            }
            frames_.push_back({ent, steer_(ent, mind, wish)});
        }
    );

    auto& control = world_->system<control_system>();
    for (const auto& written : frames_) {
        control.submit(written.fighter, written.frame);
    }
}

}  // namespace vw::game
