module vw.game;

import std;
import vw.core;
import vw.ecs;
import vw.world;

namespace vw::game {
namespace {

constexpr uint32 searches_per_tick = 2;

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

// см. docs/ENGINE.md#восприятие
auto brain_system::clear_between_(
    const vec3f& from, const vec3f& to
) const -> bool {
    const auto* grid = world_->system<ecs::world_grid_system>().grid();
    if (grid == nullptr) {
        return true;
    }
    const vec3f path     = to - from;
    const float32 length = math::length(path);
    const float32 pace   = static_cast<float32>(grid->world_units_per_voxel()) * 0.5f;
    if (length <= pace) {
        return true;
    }
    const vec3f along = path * (1.0f / length);
    for (float32 gone = pace; gone < length; gone += pace) {
        const vec3f at = from + along * gone;
        const vec3i cell{
            static_cast<int32>(std::floor(at.x)), static_cast<int32>(std::floor(at.y)),
            static_cast<int32>(std::floor(at.z))
        };
        if (!grid->get_voxel(cell).is_empty()) {
            return false;
        }
    }
    return true;
}

auto brain_system::notices_(
    const seen_fighter& self, const seen_fighter& other, const brain_profile& profile, bool known
) const -> bool {
    constexpr float32 chest_height = 14.0f;
    constexpr float32 head_height  = 24.0f;

    const float32 away = flat_distance(self.position, other.position);
    if (away > (known ? profile.forget_range : profile.sight_range)) {
        return false;
    }
    if (!known && away > profile.notice_range && away > math::epsilon) {
        const vec3f toward{other.position.x - self.position.x, 0.0f, other.position.z - self.position.z};
        const vec3f ahead{self.facing.x, 0.0f, self.facing.z};
        const float32 faced = math::length(ahead);
        const float32 edge  = std::cos(math::radians(profile.sight_half_angle_degrees));
        if (faced > math::epsilon && math::dot(ahead, toward) / (faced * away) < edge) {
            return false;
        }
    }

    const vec3f eye = self.position + vec3f{0.0f, profile.eye_height, 0.0f};
    return clear_between_(eye, other.position + vec3f{0.0f, chest_height, 0.0f}) ||
        clear_between_(eye, other.position + vec3f{0.0f, head_height, 0.0f});
}

auto brain_system::sense_(
    ecs::entity ent, brain_component& mind, float32 delta_time
) const -> void {
    const auto* self = place_of_(ent);
    if (self == nullptr) {
        mind.target_ = ecs::invalid_entity;
        mind.sees_   = false;
        return;
    }
    const auto& profile = mind.profile_;

    for (const auto& outcome : world_->system<combat_system>().outcomes()) {
        if (outcome.target != ent || outcome.result == blow_result::ignored) {
            continue;
        }
        if (const auto* striker = place_of_(outcome.attacker);
            striker != nullptr && striker->side != self->side) {
            mind.target_         = outcome.attacker;
            mind.sees_           = true;
            mind.last_seen_      = striker->position;
            mind.unseen_seconds_ = 0.0f;
        }
    }

    mind.sense_wait_ -= delta_time;
    if (mind.sense_wait_ <= 0.0f) {
        mind.sense_wait_ = profile.sense_seconds;

        const auto* seen = place_of_(mind.target_);
        if (seen != nullptr && !notices_(*self, *seen, profile, true)) {
            seen = nullptr;
        }
        if (seen == nullptr) {
            float32 nearest = std::numeric_limits<float32>::max();
            for (const auto& other : seen_) {
                if (other.side == self->side) {
                    continue;
                }
                const float32 away = flat_distance(self->position, other.position);
                if (away < nearest && notices_(*self, other, profile, false)) {
                    nearest = away;
                    seen    = &other;
                }
            }
        }
        mind.sees_ = seen != nullptr;
        if (seen != nullptr) {
            mind.target_         = seen->fighter;
            mind.last_seen_      = seen->position;
            mind.unseen_seconds_ = 0.0f;
        }
    } else if (mind.sees_) {
        if (const auto* seen = place_of_(mind.target_)) {
            mind.last_seen_ = seen->position;
        } else {
            mind.sees_ = false;
        }
    }

    if (!mind.sees_ && mind.target_.is_valid()) {
        mind.unseen_seconds_ += delta_time;
        if (place_of_(mind.target_) == nullptr || mind.unseen_seconds_ >= profile.forget_seconds) {
            mind.target_ = ecs::invalid_entity;
        }
    }
}

// см. docs/ENGINE.md#бой-по-ситуации
auto brain_system::threat_from_(
    const seen_fighter& self, const seen_fighter& target, const brain_profile& profile
) const -> threat {
    constexpr float32 faces_me   = 0.5f;
    constexpr uint32 fist_ids    = 0x10000000U;
    constexpr uint32 charge_ids  = 0x20000000U;
    constexpr uint32 shot_ids    = 0x40000000U;

    const vec3f to_me{self.position.x - target.position.x, 0.0f, self.position.z - target.position.z};
    const float32 away = math::length(to_me);
    const auto aimed_at_me = [&](const vec3f& aim) {
        const vec3f ahead{aim.x, 0.0f, aim.z};
        const float32 faced = math::length(ahead);
        return away <= math::epsilon || faced <= math::epsilon ||
            math::dot(ahead, to_me) / (faced * away) >= faces_me;
    };
    const auto* input = world_->try_get<control_component>(target.fighter);
    const vec3f looks = input != nullptr ? input->get_frame().look_forward_flat() : target.facing;

    if (const auto* bow = world_->try_get<bow_moves_component>(target.fighter);
        bow != nullptr && aimed_at_me(looks) &&
        (bow->get_bow_phase() == bow_phase::drawing || bow->get_bow_phase() == bow_phase::holding)) {
        return {threat_kind::shot, shot_ids + bow->get_arrows_loosed() + 1};
    }
    if (away > profile.threat_range) {
        return {};
    }
    if (const auto* sword = world_->try_get<sword_moves_component>(target.fighter)) {
        if (sword->is_charging() && aimed_at_me(looks)) {
            return {threat_kind::charge, charge_ids + sword->get_charge_count()};
        }
        if (sword->is_swinging() && !sword->can_cancel() && aimed_at_me(sword->get_attack_direction())) {
            return {threat_kind::strike, sword->get_swing_count() + 1};
        }
    }
    if (const auto* fists = world_->try_get<unarmed_moves_component>(target.fighter);
        fists != nullptr && fists->is_swinging() && !fists->can_cancel() && aimed_at_me(looks)) {
        return {threat_kind::strike, fist_ids + fists->get_swing_count()};
    }
    return {};
}

auto brain_system::ally_in_the_way_(
    const seen_fighter& self, const seen_fighter& target, float32 lane_width
) const -> bool {
    const vec3f lane{target.position.x - self.position.x, 0.0f, target.position.z - self.position.z};
    const float32 length = math::length(lane);
    if (length <= math::epsilon) {
        return false;
    }
    const vec3f along = lane * (1.0f / length);
    for (const auto& other : seen_) {
        if (other.side != self.side || other.fighter == self.fighter) {
            continue;
        }
        const vec3f to{other.position.x - self.position.x, 0.0f, other.position.z - self.position.z};
        const float32 gone = math::dot(to, along);
        if (gone <= 0.0f || gone >= length) {
            continue;
        }
        const vec3f aside = to - along * gone;
        if (math::length(aside) < lane_width) {
            return true;
        }
    }
    return false;
}

auto brain_system::decide_melee_(
    ecs::entity ent, brain_component& mind, float32 delta_time
) const -> brain_wish {
    brain_wish wish;
    const auto* self   = place_of_(ent);
    const auto* target = place_of_(mind.target_);
    const auto calm    = [&] {
        mind.guard_left_   = 0.0f;
        mind.retreat_left_ = 0.0f;
        mind.threat_id_    = 0;
        mind.combo_owed_   = false;
        mind.retreat_owed_ = false;
    };
    if (self == nullptr || target == nullptr) {
        mind.state_ = brain_state::idle;
        calm();
        return wish;
    }

    const auto& profile = mind.profile_;
    const auto* sword   = world_->try_get<sword_moves_component>(ent);
    const bool swinging = sword != nullptr && sword->is_swinging();

    // см. docs/ENGINE.md#восприятие
    if (!mind.sees_) {
        const float32 left = flat_distance(self->position, mind.last_seen_);
        mind.state_ = brain_state::searching;
        calm();
        if (left > math::epsilon) {
            wish.face = mind.last_seen_ - self->position;
        }
        if (left > profile.arrive_range && !swinging) {
            wish.go_to = mind.last_seen_;
        }
        return wish;
    }

    const float32 away = flat_distance(self->position, target->position);
    if (away > math::epsilon) {
        wish.face = target->position - self->position;
    }

    // см. docs/ENGINE.md#бой-по-ситуации
    const auto* guard   = world_->try_get<guard_component>(ent);
    const bool shielded = guard != nullptr && !guard->is_broken();
    const threat danger = threat_from_(*self, *target, profile);
    if (danger.kind == threat_kind::none) {
        mind.threat_id_ = 0;
    } else if (danger.kind != threat_kind::charge && shielded && !swinging) {
        if (mind.threat_id_ != danger.id) {
            const uint32 mixed = (danger.id * 2654435761U) ^ (ent.index * 40503U);
            mind.threat_id_    = danger.id;
            mind.react_left_   = profile.react_seconds;
            mind.guards_this_  = static_cast<float32>(mixed % 1000U) < profile.guard_share * 1000.0f;
            mind.guards_ += mind.guards_this_ ? 1 : 0;
        }
        if (mind.guards_this_) {
            mind.react_left_ -= delta_time;
            if (mind.react_left_ <= 0.0f) {
                mind.guard_walks_ = danger.kind == threat_kind::shot;
                mind.guard_left_  = mind.guard_walks_ ? profile.shot_linger_seconds
                                                      : profile.strike_linger_seconds;
                mind.state_       = brain_state::guarding;
                wish.guard        = true;
                if (mind.guard_walks_ && away > profile.strike_range) {
                    wish.go_to = target->position;
                }
                return wish;
            }
        }
    }
    if (mind.guard_left_ > 0.0f) {
        mind.guard_left_ -= delta_time;
        mind.state_ = brain_state::guarding;
        wish.guard  = true;
        if (mind.guard_walks_ && away > profile.strike_range) {
            wish.go_to = target->position;
        }
        return wish;
    }

    if (mind.retreat_left_ > 0.0f) {
        mind.retreat_left_ -= delta_time;
        if (away < profile.retreat_range) {
            mind.state_   = brain_state::retreating;
            wish.back_off = true;
            wish.guard    = shielded;
            return wish;
        }
        mind.retreat_left_ = 0.0f;
    }

    const bool closing = mind.state_ != brain_state::striking && mind.state_ != brain_state::guarding;
    const float32 near = closing ? profile.strike_range : std::max(profile.reach_range, profile.strike_range);
    mind.wait_left_    = std::max(mind.wait_left_ - delta_time, 0.0f);
    const bool level   = std::abs(target->position.y - self->position.y) <= profile.reach_height;
    if ((away > near || !level) && !swinging) {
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
    if (mind.retreat_owed_) {
        mind.retreat_owed_ = false;
        mind.retreat_left_ = profile.retreat_seconds;
        mind.state_        = brain_state::retreating;
        ++mind.retreats_;
        wish.back_off = true;
        wish.guard    = shielded;
        return wish;
    }
    if (danger.kind == threat_kind::charge) {
        mind.wait_left_ = std::min(mind.wait_left_, profile.react_seconds);
    }

    if (mind.wait_left_ <= 0.0f && !world_->get<humanoid_component>(ent).is_body_locked() &&
        !ally_in_the_way_(*self, *target, profile.ally_lane_width)) {
        ++mind.strikes_;
        wish.heavy  = profile.heavy_every > 0 && mind.strikes_ % profile.heavy_every == 0;
        wish.strike = !wish.heavy;
        if (wish.strike) {
            ++mind.plain_strikes_;
            mind.combo_owed_ = profile.combo_every > 0 && mind.plain_strikes_ % profile.combo_every == 0;
        }
        mind.wait_left_ = profile.strike_pause_seconds;
        if (profile.retreat_every > 0 && ++mind.series_ >= profile.retreat_every) {
            mind.series_       = 0;
            mind.retreat_owed_ = true;
        }
    }
    return wish;
}

auto brain_system::walker_of_(
    ecs::entity ent
) const -> walker_shape {
    walker_shape walker;
    if (const auto* body = world_->try_get<humanoid_component>(ent);
        body != nullptr && body->get_standing_extents().y > 0.0f) {
        walker.half_width = body->get_standing_extents().x * 0.5f;
        walker.height     = body->get_standing_extents().y;
    } else if (const auto* box = world_->try_get<ecs::box_collider_component>(ent)) {
        walker.half_width = box->get_extents().x * 0.5f;
        walker.height     = box->get_extents().y;
    }
    if (const auto* legs = world_->try_get<ecs::character_controller_component>(ent)) {
        walker.leg_voxels = legs->get_leg_voxels();
    }
    return walker;
}

// см. docs/ENGINE.md#поиск-пути
auto brain_system::way_to_(
    ecs::entity ent, brain_component& mind, const vec3f& goal, float32 delta_time
) -> std::optional<vec3f> {
    const auto* grid = world_->system<ecs::world_grid_system>().grid();
    const auto* self = place_of_(ent);
    if (grid == nullptr || self == nullptr) {
        return goal;
    }
    const float32 unit = static_cast<float32>(grid->world_units_per_voxel());

    const walker_shape walker = walker_of_(ent);

    mind.path_wait_ -= delta_time;
    const bool moved = flat_distance(mind.path_goal_, goal) > unit * 1.5f ||
        std::abs(mind.path_goal_.y - goal.y) > unit;
    if ((!mind.path_known_ || mind.path_wait_ <= 0.0f || moved) && searches_left_ > 0) {
        --searches_left_;
        mind.path_known_  = true;
        mind.path_wait_   = mind.profile_.path_seconds;
        mind.path_goal_   = goal;
        mind.path_at_     = 0;
        mind.path_direct_ = paths_.walks_straight(*grid, walker, self->position, goal);
        mind.path_.clear();
        if (!mind.path_direct_) {
            static_cast<void>(paths_.find(*grid, walker, self->position, goal, mind.path_));
        }
    }
    if (!mind.path_known_ || mind.path_direct_) {
        return goal;
    }

    const float32 arrive = unit * 0.45f;
    while (mind.path_at_ < mind.path_.size() &&
           flat_distance(self->position, mind.path_[mind.path_at_]) < arrive &&
           std::abs(self->position.y - mind.path_[mind.path_at_].y) < unit) {
        ++mind.path_at_;
    }
    if (mind.path_at_ + 1 < mind.path_.size() &&
        paths_.walks_straight(*grid, walker, self->position, mind.path_[mind.path_at_ + 1])) {
        ++mind.path_at_;
    }
    if (mind.path_at_ >= mind.path_.size()) {
        return std::nullopt;
    }
    return mind.path_[mind.path_at_];
}

// см. docs/ENGINE.md#мозг
auto brain_system::steer_(
    ecs::entity ent, brain_component& mind, const brain_wish& wish, float32 delta_time
) -> input_frame {
    input_frame frame;
    std::optional<vec3f> aim;
    if (wish.go_to) {
        aim = way_to_(ent, mind, *wish.go_to, delta_time);
    } else {
        mind.path_known_ = false;
    }

    const auto* self = place_of_(ent);
    if (aim && self != nullptr && flat_distance(self->position, *aim) > math::epsilon) {
        mind.look_yaw_degrees_ =
            math::degrees(std::atan2(aim->x - self->position.x, aim->z - self->position.z));
        frame.move_forward = 1.0f;
    } else if (wish.face && !wish.go_to) {
        mind.look_yaw_degrees_ = math::degrees(std::atan2(wish.face->x, wish.face->z));
    }
    if (wish.back_off && wish.face && self != nullptr) {
        const auto* grid   = world_->system<ecs::world_grid_system>().grid();
        const float32 run  = math::length(vec3f{wish.face->x, 0.0f, wish.face->z});
        const float32 unit = grid != nullptr ? static_cast<float32>(grid->world_units_per_voxel()) : 0.0f;
        if (run > math::epsilon) {
            const vec3f behind = self->position -
                vec3f{wish.face->x, 0.0f, wish.face->z} * (unit * 1.5f / run);
            if (grid == nullptr || paths_.walks_straight(*grid, walker_of_(ent), self->position, behind)) {
                frame.move_forward = -1.0f;
            }
        }
    }
    frame.look_yaw_degrees = mind.look_yaw_degrees_;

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
                seen_.push_back({
                    ent, placed.get_position(), turned(placed.get_rotation(), {0.0f, 0.0f, 1.0f}),
                    std::to_underlying(side.get_faction()),
                });
            }
        }
    );

    frames_.clear();
    searches_left_ = searches_per_tick;
    world_->for_each<brain_component, control_component>(
        [&](ecs::entity ent, brain_component& mind, const control_component&) {
            if (world_->has<surface_placement_component>(ent)) {
                return;
            }
            sense_(ent, mind, delta_time);
            brain_wish wish;
            switch (mind.profile_.behavior) {
                case brain_behavior::melee:
                    wish = decide_melee_(ent, mind, delta_time);
                    break;
            }
            frames_.push_back({ent, steer_(ent, mind, wish, delta_time)});
        }
    );

    auto& control = world_->system<control_system>();
    for (const auto& written : frames_) {
        control.submit(written.fighter, written.frame);
    }
}

}  // namespace vw::game
