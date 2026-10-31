module vw.game;

import std;
import vw.core;
import vw.ecs;
import vw.world;
import vw.physics;

namespace vw::game {
namespace {

constexpr float32 aim_tolerance_degrees = 15.0f;

}  // namespace

brain_context::brain_context(
    ecs::world& w
)
    : world_{&w} {}

auto brain_context::share_of(uint32 seed, uint32 salt) -> float32 {
    const uint32 mixed = ((seed + 1U) * 2654435761U) ^ ((salt + 1U) * 2246822519U);
    return static_cast<float32>((mixed >> 8) % 1000U) / 1000.0f;
}

auto brain_context::wrapped(float32 angle) -> float32 {
    return std::atan2(std::sin(angle), std::cos(angle));
}

auto brain_context::looks_at(float32 look_yaw_degrees, const vec3f& from, const vec3f& to) -> bool {
    const float32 yaw = std::atan2(to.x - from.x, to.z - from.z);
    const float32 off = math::degrees(wrapped(yaw - math::radians(look_yaw_degrees)));
    return std::abs(off) <= aim_tolerance_degrees;
}

auto brain_context::flat_distance(const vec3f& from, const vec3f& to) -> float32 {
    const float32 x = to.x - from.x;
    const float32 z = to.z - from.z;
    return std::sqrt((x * x) + (z * z));
}

auto brain_context::tactic_of(
    brain_behavior behavior
) const -> brain_tactic* {
    return tactics_[std::to_underlying(behavior)];
}

auto brain_context::set_tactic(
    brain_behavior behavior, brain_tactic* tactic
) -> void {
    tactics_[std::to_underlying(behavior)] = tactic;
}

auto brain_context::look(
    std::span<const blow_outcome> blows
) -> void {
    blows_ = blows;
    seen_.clear();
    world_->for_each<faction_component, body_status_component, ecs::transform_component>(
        [&](ecs::entity ent, const faction_component& side, const body_status_component& body,
            const ecs::transform_component& placed) {
            if (!body.dead && !world_->has<surface_placement_component>(ent)) {
                seen_.push_back({
                    ent, placed.get_position(), turned(placed.get_rotation(), {0.0f, 0.0f, 1.0f}),
                    std::to_underlying(side.get_faction()),
                });
            }
        }
    );
}

auto brain_context::place_of(
    ecs::entity fighter
) const -> const seen_fighter* {
    const auto found = std::ranges::find(seen_, fighter, &seen_fighter::fighter);
    return found != seen_.end() ? &*found : nullptr;
}

// см. docs/architecture/game-ai.md#ии-и-арена
auto brain_context::clear_between(
    const vec3f& from, const vec3f& to
) const -> bool {
    const auto* grid = world_->system<ecs::world_grid_system>().grid();
    if (grid == nullptr) {
        return true;
    }
    const ecs::grid_voxels field{*grid};
    return !world_->system<ecs::physics_system>().space().cast_ray(&field, from, to, 0).has_value();
}

auto brain_context::notices(
    const seen_fighter& self, const seen_fighter& other, const brain_profile& profile, bool known
) const -> bool {
    constexpr float32 chest_height = 14.0f;
    constexpr float32 head_height  = 24.0f;

    const float32 away = flat_distance(self.position, other.position);
    if (away > (known ? profile.senses.forget_range : profile.senses.sight_range)) {
        return false;
    }
    if (!known && away > profile.senses.notice_range && away > math::epsilon) {
        const vec3f toward{other.position.x - self.position.x, 0.0f, other.position.z - self.position.z};
        const vec3f ahead{self.facing.x, 0.0f, self.facing.z};
        const float32 faced = math::length(ahead);
        const float32 edge  = std::cos(math::radians(profile.senses.sight_half_angle_degrees));
        if (faced > math::epsilon && math::dot(ahead, toward) / (faced * away) < edge) {
            return false;
        }
    }

    const vec3f eye = self.position + vec3f{0.0f, profile.senses.eye_height, 0.0f};
    return clear_between(eye, other.position + vec3f{0.0f, chest_height, 0.0f}) ||
        clear_between(eye, other.position + vec3f{0.0f, head_height, 0.0f});
}

auto brain_context::sense(
    ecs::entity ent, brain_component& mind, float32 delta_time
) const -> void {
    const auto* self = place_of(ent);
    if (self == nullptr) {
        mind.sight.target = ecs::invalid_entity;
        mind.sight.sees   = false;
        return;
    }
    const auto& profile = mind.profile;

    // см. docs/architecture/game-ai.md#ии-и-арена
    mind.sight.retarget_left = std::max(mind.sight.retarget_left - delta_time, 0.0f);
    for (const auto& outcome : blows_) {
        if (outcome.target != ent || outcome.result == blow_result::ignored) {
            continue;
        }
        const bool kept = mind.sight.sees && place_of(mind.sight.target) != nullptr &&
            outcome.attacker != mind.sight.target && mind.sight.retarget_left > 0.0f;
        if (const auto* striker = place_of(outcome.attacker);
            striker != nullptr && striker->side != self->side && !kept) {
            if (outcome.attacker != mind.sight.target) {
                mind.sight.retarget_left = profile.senses.retarget_seconds;
            }
            mind.sight.target         = outcome.attacker;
            mind.sight.sees           = true;
            mind.sight.last_seen      = striker->position;
            mind.sight.unseen_seconds = 0.0f;
        }
    }

    mind.sight.sense_wait -= delta_time;
    if (mind.sight.sense_wait <= 0.0f) {
        mind.sight.sense_wait = profile.senses.sense_seconds;

        const auto* seen = place_of(mind.sight.target);
        if (seen != nullptr && !notices(*self, *seen, profile, true)) {
            seen = nullptr;
        }
        if (seen == nullptr) {
            float32 nearest = std::numeric_limits<float32>::max();
            for (const auto& other : seen_) {
                if (other.side == self->side || !within_leash(mind, other.position)) {
                    continue;
                }
                const float32 away = flat_distance(self->position, other.position);
                if (away < nearest && notices(*self, other, profile, false)) {
                    nearest = away;
                    seen    = &other;
                }
            }
        }
        mind.sight.sees = seen != nullptr;
        if (seen != nullptr) {
            mind.sight.target         = seen->fighter;
            mind.sight.last_seen      = seen->position;
            mind.sight.unseen_seconds = 0.0f;
        }
    } else if (mind.sight.sees) {
        if (const auto* seen = place_of(mind.sight.target)) {
            mind.sight.last_seen = seen->position;
        } else {
            mind.sight.sees = false;
        }
    }

    if (!mind.sight.sees && mind.sight.target.is_valid()) {
        mind.sight.unseen_seconds += delta_time;
        if (place_of(mind.sight.target) == nullptr || mind.sight.unseen_seconds >= profile.senses.forget_seconds) {
            mind.sight.target = ecs::invalid_entity;
        }
    }

    // см. docs/architecture/game-ai.md#ии-и-арена
    if (mind.sight.target.is_valid() && !within_leash(mind, self->position)) {
        mind.sight.target = ecs::invalid_entity;
        mind.sight.sees   = false;
    }
}

// см. docs/architecture/game-ai.md#ии-и-арена
auto brain_context::threat_from(
    const seen_fighter& self, const seen_fighter& target, const brain_profile& profile
) const -> threat {
    constexpr float32 faces_me = 0.5f;

    const vec3f to_me{self.position.x - target.position.x, 0.0f, self.position.z - target.position.z};
    const float32 away = math::length(to_me);
    const auto aimed_at_me = [&](const vec3f& aim) {
        const vec3f ahead{aim.x, 0.0f, aim.z};
        const float32 faced = math::length(ahead);
        return away <= math::epsilon || faced <= math::epsilon ||
            math::dot(ahead, to_me) / (faced * away) >= faces_me;
    };
    const auto* tell = world_->try_get<combat_tell_component>(target.fighter);
    if (tell == nullptr || tell->kind == threat_kind::none ||
        (tell->kind != threat_kind::shot && away > profile.reflexes.threat_range) || !aimed_at_me(tell->aim)) {
        return {};
    }
    return {tell->kind, tell->id};
}

auto brain_context::ally_in_the_way(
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
        if (gone <= 0.0f || gone >= length - lane_width) {
            continue;
        }
        const vec3f aside = to - along * gone;
        if (math::length(aside) < lane_width) {
            return true;
        }
    }
    return false;
}

auto brain_context::within_leash(
    const brain_component& mind, const vec3f& at
) const -> bool {
    const auto* leader = place_of(mind.follow.leader);
    return leader == nullptr || flat_distance(leader->position, at) <= mind.profile.senses.leash_range;
}

}  // namespace vw::game
