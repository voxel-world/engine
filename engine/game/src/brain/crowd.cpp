module vw.game;

import std;
import vw.core;
import vw.ecs;
import vw.world;
import vw.physics;

namespace vw::game {
namespace {

constexpr float32 leader_moving_pace = 10.0f;
constexpr float32 leader_glance_share = 0.25f;
constexpr uint32 idle_salt = 0x9E3779B1U;
constexpr float32 shortest_shuffle = 8.0f;
constexpr float32 shuffle_arrive_share = 0.25f;

}  // namespace

auto brain_context::lay_trails() -> void {
    for (auto& trail : trails_) {
        trail.followed = false;
    }
    world_->for_each<brain_component>([&](ecs::entity, const brain_component& mind) {
        const auto* leader = place_of(mind.follow.leader);
        if (leader == nullptr) {
            return;
        }
        auto found = std::ranges::find(trails_, mind.follow.leader, &leader_trail::leader);
        if (found == trails_.end()) {
            found = trails_.insert(trails_.end(), leader_trail{.leader = mind.follow.leader});
        }
        found->followed = true;
        auto& points    = found->points;
        if (points.empty() || flat_distance(points.back(), leader->position) >= crowd_.trail.trail_step ||
            std::abs(points.back().y - leader->position.y) >= crowd_.trail.trail_step) {
            points.push_back(leader->position);
            if (points.size() > crowd_.trail.trail_points) {
                points.erase(points.begin());
            }
        }
    });
    std::erase_if(trails_, [](const leader_trail& trail) { return !trail.followed; });
}

auto brain_context::trail_spot_(
    ecs::entity leader, uint32 rank
) const -> std::optional<vec3f> {
    const auto found = std::ranges::find(trails_, leader, &leader_trail::leader);
    if (found == trails_.end() || found->points.empty()) {
        return std::nullopt;
    }
    const auto& points   = found->points;
    const float32 wanted = crowd_.following.follow_gap * static_cast<float32>(rank + 1);
    float32 gone         = 0.0f;
    for (std::size_t at = points.size() - 1; at > 0; --at) {
        gone += flat_distance(points[at], points[at - 1]);
        if (gone >= wanted) {
            return points[at - 1];
        }
    }
    return points.front();
}

// см. docs/architecture/game-ai.md#ии-и-арена
auto brain_context::follow_leader(
    ecs::entity ent, brain_component& mind, float32 delta_time
) const -> brain_wish {
    brain_wish wish;
    const auto* self   = place_of(ent);
    const auto* leader = place_of(mind.follow.leader);
    if (self == nullptr || leader == nullptr) {
        mind.follow.catching_up = false;
        return wish;
    }
    const auto& profile = mind.profile;
    mind.state          = brain_state::following;

    const vec3f looks{leader->facing.x, 0.0f, leader->facing.z};
    const float32 facing = math::length(looks);
    const vec3f ahead    = facing > math::epsilon ? looks * (1.0f / facing) : vec3f{0.0f, 0.0f, 1.0f};
    const vec3f right{ahead.z, 0.0f, -ahead.x};
    const auto* grid          = world_->system<ecs::world_grid_system>().grid();
    const walker_shape walker = walker_of(ent);
    const auto walks          = [&](const vec3f& from, const vec3f& to) {
        return grid == nullptr || paths_.walks_straight(*grid, walker, from, to);
    };

    if (const auto* body = world_->try_get<ecs::rigid_body_component>(mind.follow.leader)) {
        const vec3f going{body->velocity.x, 0.0f, body->velocity.z};
        const float32 pace = math::length(going);
        const vec3f to{self->position.x - leader->position.x, 0.0f, self->position.z - leader->position.z};
        const vec3f heading = pace > math::epsilon ? going * (1.0f / pace) : ahead;
        const float32 along = math::dot(to, heading);
        const vec3f aside   = to - heading * along;
        const float32 off   = math::length(aside);
        if (pace > leader_moving_pace && along > 0.0f && along < crowd_.following.yield_range &&
            off < crowd_.following.follow_lane_width) {
            const vec3f away =
                off > math::epsilon ? aside * (1.0f / off) : vec3f{heading.z, 0.0f, -heading.x};
            const vec3f step = self->position + away * crowd_.following.yield_aside;
            wish.go_to       = walks(self->position, step)
                ? step
                : self->position + heading * crowd_.following.yield_range;
            mind.follow.catching_up = true;
            return wish;
        }
    }

    const auto spot_free = [&](const vec3f& at) {
        if (!walks(leader->position, at)) {
            return false;
        }
        const float32 gap = crowd_.following.follow_spot_gap;
        bool free         = true;
        world_->for_each<brain_component>([&](ecs::entity other, const brain_component& theirs) {
            if (other == ent || theirs.follow.leader != mind.follow.leader) {
                return;
            }
            const auto* their = place_of(other);
            if (theirs.follow.offset) {
                free = free && flat_distance(leader->position + *theirs.follow.offset, at) >= gap;
            } else if (their != nullptr) {
                free = free && flat_distance(their->position, at) >= gap;
            }
        });
        return free;
    };
    const auto roll_offset = [&] {
        const float32 arc  = math::radians(crowd_.following.follow_arc_degrees);
        const float32 span = crowd_.following.follow_far - crowd_.following.follow_near;
        for (uint32 attempt = 0; attempt < crowd_.following.follow_spot_tries; ++attempt) {
            ++mind.follow.rolls;
            const float32 side  = share_of(ent.index, mind.follow.rolls * 2U);
            const float32 far   = share_of(ent.index, mind.follow.rolls * 2U + 1U);
            const float32 turn  = (side * 2.0f - 1.0f) * arc;
            const float32 reach = crowd_.following.follow_near + span * far;
            const vec3f back    = ahead * -std::cos(turn) + right * std::sin(turn);
            const vec3f offset  = back * reach;
            if (spot_free(leader->position + offset)) {
                mind.follow.offset = offset;
                return;
            }
        }
        mind.follow.offset.reset();
    };

    const float32 apart = flat_distance(self->position, leader->position);
    if (!mind.follow.catching_up && apart > crowd_.following.follow_settle_range) {
        mind.follow.catching_up = true;
        mind.follow.shuffling   = false;
        roll_offset();
    }
    if (mind.follow.catching_up && mind.follow.offset &&
        !walks(leader->position, leader->position + *mind.follow.offset)) {
        roll_offset();
    }
    std::optional<vec3f> spot;
    if (mind.follow.offset) {
        spot = leader->position + *mind.follow.offset;
    } else {
        spot = trail_spot_(mind.follow.leader, mind.follow.rank);
    }
    const vec3f place = spot.value_or(leader->position);
    const float32 arrive =
        profile.legs.arrive_range * (mind.follow.shuffling ? shuffle_arrive_share : 1.0f);
    if (mind.follow.catching_up && flat_distance(self->position, place) < arrive) {
        mind.follow.catching_up = false;
        mind.follow.shuffling   = false;
    }
    if (mind.follow.catching_up) {
        mind.follow.idle_face.reset();
        wish.go_to = place;
        return wish;
    }

    // см. docs/architecture/game-ai.md#ии-и-арена
    const auto roll = [&](uint32 part) {
        return share_of(ent.index, idle_salt + mind.follow.idle_rolls * 4U + part);
    };
    const auto between = [](const vec2f& range, float32 share) {
        return range.x + (range.y - range.x) * share;
    };
    mind.follow.idle_left -= delta_time;
    mind.follow.shuffle_left -= delta_time;
    if (mind.follow.idle_left <= 0.0f) {
        ++mind.follow.idle_rolls;
        mind.follow.idle_left = between(crowd_.following.follow_idle_seconds, roll(0));
        const vec3f out{
            self->position.x - leader->position.x, 0.0f, self->position.z - leader->position.z
        };
        const float32 reach = math::length(out);
        const vec3f outward = reach > math::epsilon ? out * (1.0f / reach) : ahead * -1.0f;
        if (roll(1) < leader_glance_share) {
            mind.follow.idle_face = outward * -1.0f;
        } else {
            const float32 turn = (roll(2) * 2.0f - 1.0f) * math::radians(crowd_.following.follow_arc_degrees);
            const vec3f side{outward.z, 0.0f, -outward.x};
            mind.follow.idle_face = outward * std::cos(turn) + side * std::sin(turn);
        }
    }
    if (mind.follow.shuffle_left <= 0.0f && mind.follow.offset) {
        mind.follow.shuffle_left = between(crowd_.following.follow_shuffle_seconds, roll(3));
        const vec3f from         = *mind.follow.offset;
        const float32 edge       = std::cos(math::radians(crowd_.following.follow_arc_degrees));
        const float32 widest     = crowd_.following.follow_shuffle_range - shortest_shuffle;
        for (uint32 attempt = 0; attempt < crowd_.following.follow_spot_tries; ++attempt) {
            if (mind.follow.catching_up) {
                break;
            }
            ++mind.follow.idle_rolls;
            const float32 bearing = roll(1) * 2.0f * std::numbers::pi_v<float32>;
            const float32 step    = shortest_shuffle + roll(2) * widest;
            const vec3f offset    = from + vec3f{std::cos(bearing), 0.0f, std::sin(bearing)} * step;
            const float32 reach   = math::length(vec3f{offset.x, 0.0f, offset.z});
            const bool in_ring    = reach >= crowd_.following.follow_near && reach <= crowd_.following.follow_far;
            const bool behind     =
                reach > math::epsilon && math::dot(offset, ahead * -1.0f) / reach >= edge;
            if (in_ring && behind && spot_free(leader->position + offset)) {
                mind.follow.offset      = offset;
                mind.follow.catching_up = true;
                mind.follow.shuffling   = true;
            }
        }
    }
    if (mind.follow.idle_face) {
        wish.face = *mind.follow.idle_face;
    }
    return wish;
}

// см. docs/architecture/game-ai.md#ии-и-арена
auto brain_context::ring_spot(
    const vec3f& centre, int32 slot, ecs::entity brain
) const -> vec3f {
    const float32 sector = 2.0f * std::numbers::pi_v<float32> /
        static_cast<float32>(std::max(crowd_.ring.ring_slots, 1U));
    const float32 turn   = (sector * static_cast<float32>(slot)) +
        (sector * 0.6f * (share_of(brain.index, 1U) - 0.5f));
    const float32 reach  = crowd_.ring.ring_range * (0.85f + (0.35f * share_of(brain.index, 2U)));
    return centre + vec3f{std::sin(turn), 0.0f, std::cos(turn)} * reach;
}

auto brain_context::note_crowd_(
    ecs::entity ent
) -> void {
    standing_.clear();
    if (const auto* self = place_of(ent)) {
        for (const auto& other : seen_) {
            if (other.side == self->side && other.fighter != ent) {
                standing_.push_back(other.position);
            }
        }
    }
    paths_.set_crowd(standing_);
}

auto brain_context::share_turns(
    float32 delta_time
) -> void {
    claims_.clear();
    world_->for_each<ecs::edit<brain_component>>([&](ecs::entity ent, brain_component& mind) {
        mind.crowd.token_rest = std::max(mind.crowd.token_rest - delta_time, 0.0f);
        const auto* self      = place_of(ent);
        const auto* target    = place_of(mind.sight.target);
        const auto* tactic    = tactic_of(mind.profile.behavior);
        if (self == nullptr || target == nullptr || !mind.sight.sees || mind.asleep || tactic == nullptr ||
            !tactic->takes_turns()) {
            mind.crowd.has_token = false;
            mind.crowd.ring_slot = -1;
            return;
        }
        claims_.push_back({
            &mind, ent, mind.sight.target, self->position, target->position,
            flat_distance(self->position, target->position),
        });
    });

    const float32 keeps_within = crowd_.ring.ring_range * 0.8f;
    std::ranges::sort(claims_, [keeps_within](const turn_claim& a, const turn_claim& b) {
        if (a.target != b.target) {
            return a.target.index < b.target.index;
        }
        const bool a_keeps = a.mind->crowd.has_token && a.away < keeps_within;
        const bool b_keeps = b.mind->crowd.has_token && b.away < keeps_within;
        if (a_keeps != b_keeps) {
            return a_keeps;
        }
        const bool a_rests = a.mind->crowd.token_rest > 0.0f;
        const bool b_rests = b.mind->crowd.token_rest > 0.0f;
        if (a_rests != b_rests) {
            return b_rests;
        }
        if (a.away != b.away) {
            return a.away < b.away;
        }
        return a.brain.index < b.brain.index;
    });

    const auto slots = static_cast<int32>(std::clamp(crowd_.ring.ring_slots, 1U, 31U));
    turns_.clear();
    for (std::size_t first = 0; first < claims_.size();) {
        std::size_t last = first;
        while (last < claims_.size() && claims_[last].target == claims_[first].target) {
            ++last;
        }

        uint32 granted = 0;
        uint32 taken   = 0;
        std::array<float32, 8> sides{};
        const float32 spread = math::radians(crowd_.ring.attack_spread_degrees);
        for (std::size_t at = first; at < last; ++at) {
            auto& mind           = *claims_[at].mind;
            mind.crowd.has_token = granted < crowd_.tokens.attackers_per_target;
            if (mind.crowd.has_token) {
                const vec3f from  = claims_[at].position - claims_[at].target_position;
                float32 side      = std::atan2(from.x, from.z);
                const bool chosen = mind.crowd.flanks;
                mind.crowd.flanks = false;
                for (uint32 before = 0; before < granted && before < sides.size(); ++before) {
                    const float32 apart = wrapped(side - sides[before]);
                    if (std::abs(apart) < spread) {
                        const float32 lean = chosen ? wrapped(mind.crowd.approach_yaw - sides[before]) : apart;
                        side               = sides[before] + (lean >= 0.0f ? spread : -spread);
                        mind.crowd.flanks  = true;
                    }
                }
                mind.crowd.approach_yaw = side;
                if (granted < sides.size()) {
                    sides[granted] = side;
                }
                ++granted;
                mind.crowd.ring_slot = -1;
            } else if (mind.crowd.ring_slot >= 0 && mind.crowd.ring_slot < slots &&
                       (taken & (1U << mind.crowd.ring_slot)) == 0) {
                taken |= 1U << mind.crowd.ring_slot;
            } else {
                mind.crowd.ring_slot = -1;
            }
        }
        for (std::size_t at = first; at < last; ++at) {
            auto& mind = *claims_[at].mind;
            if (mind.crowd.has_token || mind.crowd.ring_slot >= 0) {
                continue;
            }
            float32 nearest = std::numeric_limits<float32>::max();
            for (int32 slot = 0; slot < slots; ++slot) {
                if ((taken & (1U << slot)) != 0) {
                    continue;
                }
                const float32 away =
                    flat_distance(
                        claims_[at].position,
                        ring_spot(claims_[at].target_position, slot, claims_[at].brain)
                    );
                if (away < nearest) {
                    nearest              = away;
                    mind.crowd.ring_slot = slot;
                }
            }
            if (mind.crowd.ring_slot >= 0) {
                taken |= 1U << mind.crowd.ring_slot;
            }
        }
        turns_.push_back({.target = claims_[first].target, .taken = granted});
        first = last;
    }
    spread_waiting_(delta_time);
}

// см. docs/architecture/game-ai.md#ии-и-арена
auto brain_context::spread_waiting_(
    float32 delta_time
) -> void {
    const auto turns_on = [&](ecs::entity target) {
        return std::ranges::find(turns_, target, &target_turns::target);
    };
    for (const turn_claim& claim : claims_) {
        auto& mind = *claim.mind;
        if (mind.crowd.has_token) {
            mind.crowd.token_wait = 0.0f;
            continue;
        }
        mind.crowd.token_wait += delta_time;
        if (mind.crowd.token_wait < crowd_.tokens.wait_before_switch_seconds) {
            continue;
        }
        mind.crowd.token_wait    = 0.0f;
        const auto* self         = place_of(claim.brain);
        const seen_fighter* free = nullptr;
        float32 nearest          = std::numeric_limits<float32>::max();
        for (const auto& other : seen_) {
            const auto turns = turns_on(other.fighter);
            if (other.side == self->side || other.fighter == claim.target ||
                (turns != turns_.end() && turns->taken >= crowd_.tokens.attackers_per_target) ||
                !within_leash(mind, other.position)) {
                continue;
            }
            const float32 away = flat_distance(self->position, other.position);
            if (away < nearest && notices(*self, other, mind.profile, false)) {
                nearest = away;
                free    = &other;
            }
        }
        if (free == nullptr) {
            continue;
        }
        if (const auto turns = turns_on(free->fighter); turns != turns_.end()) {
            ++turns->taken;
        } else {
            turns_.push_back({.target = free->fighter, .taken = 1});
        }
        mind.sight.target         = free->fighter;
        mind.sight.last_seen      = free->position;
        mind.sight.unseen_seconds = 0.0f;
        mind.crowd.ring_slot      = -1;
    }
}

// см. docs/architecture/game-ai.md#ии-и-арена
auto brain_context::pace_behind_(
    ecs::entity ent, brain_component& mind, const seen_fighter& self, const vec3f& heading,
    float32 delta_time
) const -> float32 {
    constexpr float32 moving_speed = 10.0f;
    constexpr float32 same_way     = 0.5f;
    constexpr float32 slowest_pace = 0.15f;

    float32 nearest = crowd_.following.follow_gap;
    for (const auto& other : seen_) {
        if (other.side != self.side || other.fighter == ent) {
            continue;
        }
        const vec3f to{other.position.x - self.position.x, 0.0f, other.position.z - self.position.z};
        const float32 ahead = math::dot(to, heading);
        if (ahead <= 0.0f || ahead >= nearest) {
            continue;
        }
        const float32 aside = std::abs((to.x * heading.z) - (to.z * heading.x));
        if (aside > crowd_.following.follow_lane_width) {
            continue;
        }
        const auto* body = world_->try_get<ecs::rigid_body_component>(other.fighter);
        if (body == nullptr) {
            continue;
        }
        const vec3f speed{body->velocity.x, 0.0f, body->velocity.z};
        const float32 pace = math::length(speed);
        if (pace < moving_speed || math::dot(speed, heading) / pace < same_way) {
            continue;
        }
        nearest = ahead;
    }

    if (nearest >= crowd_.following.follow_gap) {
        mind.follow.wait = std::min(mind.follow.wait + delta_time, 0.0f);
        return 1.0f;
    }
    if (mind.follow.wait < 0.0f) {
        mind.follow.wait += delta_time;
        return 1.0f;
    }

    const float32 room = crowd_.following.follow_gap - crowd_.following.follow_close_gap;
    const float32 pace = room > math::epsilon ? (nearest - crowd_.following.follow_close_gap) / room : 0.0f;
    if (pace >= slowest_pace) {
        mind.follow.wait = 0.0f;
        return std::min(pace, 1.0f);
    }
    mind.follow.wait += delta_time;
    if (mind.follow.wait >= crowd_.following.follow_patience_seconds) {
        mind.follow.wait = -crowd_.following.follow_push_seconds;
    }
    return 0.0f;
}

auto brain_context::start_volleys(
    float32 delta_time
) -> void {
    clock_seconds_ += delta_time;
    std::erase_if(draws_begun_, [&](const auto& begun) {
        return clock_seconds_ - begun.second > crowd_.volley_gap_seconds * 4.0f;
    });
}

// см. docs/architecture/game-ai.md#ии-и-арена
auto brain_context::take_volley(
    ecs::entity target
) -> bool {
    const auto begun  = std::ranges::find(draws_begun_, target, &std::pair<ecs::entity, float32>::first);
    const float32 gap = crowd_.volley_gap_seconds;
    if (begun != draws_begun_.end() && clock_seconds_ - begun->second < gap) {
        return false;
    }
    if (begun != draws_begun_.end()) {
        begun->second = clock_seconds_;
    } else {
        draws_begun_.emplace_back(target, clock_seconds_);
    }
    return true;
}

}  // namespace vw::game
