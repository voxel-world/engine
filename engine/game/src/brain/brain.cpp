module vw.game;

import std;
import vw.core;
import vw.ecs;
import vw.world;
import vw.physics;

namespace vw::game {
namespace {

constexpr uint32 searches_per_tick = 2;
constexpr uint32 nodes_per_tick    = 400;
constexpr float32 longest_charge_seconds = 2.5f;
constexpr float32 leader_moving_pace     = 10.0f;
constexpr float32 skill_pause_seconds    = 0.5f;
constexpr float32 min_turning_pace       = 0.2f;
constexpr float32 aim_tolerance_degrees  = 15.0f;
constexpr float32 leader_glance_share    = 0.25f;
constexpr uint32 idle_salt               = 0x9E3779B1U;
constexpr float32 shortest_shuffle       = 8.0f;
constexpr float32 shuffle_arrive_share   = 0.25f;

auto share_of(uint32 seed, uint32 salt) -> float32 {
    const uint32 mixed = ((seed + 1U) * 2654435761U) ^ ((salt + 1U) * 2246822519U);
    return static_cast<float32>((mixed >> 8) % 1000U) / 1000.0f;
}

auto wrapped(float32 angle) -> float32 {
    return std::atan2(std::sin(angle), std::cos(angle));
}

auto looks_at(float32 look_yaw_degrees, const vec3f& from, const vec3f& to) -> bool {
    const float32 yaw = std::atan2(to.x - from.x, to.z - from.z);
    const float32 off = math::degrees(wrapped(yaw - math::radians(look_yaw_degrees)));
    return std::abs(off) <= aim_tolerance_degrees;
}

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
    if (const auto* placed = world_->try_get<ecs::transform_component>(fighter)) {
        const vec3f facing     = turned(placed->get_rotation(), {0.0f, 0.0f, 1.0f});
        mind.look_yaw_degrees_ = math::degrees(std::atan2(facing.x, facing.z));
    }
    world_->modify(fighter).with(std::move(mind));
    world_->system<humanoid_system>().keep_watch(fighter, true);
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
    world_->system<humanoid_system>().keep_watch(fighter, false);
    world_->system<control_system>().submit(fighter, rest);
}

// см. docs/ENGINE.md#следование
auto brain_system::follow(
    ecs::entity fighter, ecs::entity leader
) -> void {
    auto* mind = world_->try_get<brain_component>(fighter);
    if (mind == nullptr) {
        return;
    }
    uint32 rank = 0;
    world_->for_each<brain_component>([&](ecs::entity other, const brain_component& theirs) {
        if (other != fighter && leader.is_valid() && theirs.leader_ == leader) {
            ++rank;
        }
    });
    mind->leader_      = leader;
    mind->follow_rank_ = rank;
    mind->catching_up_ = false;
    mind->follow_offset_.reset();
}

auto brain_system::within_leash_(
    const brain_component& mind, const vec3f& at
) const -> bool {
    const auto* leader = place_of_(mind.leader_);
    return leader == nullptr || flat_distance(leader->position, at) <= mind.profile_.leash_range;
}

auto brain_system::lay_trails_() -> void {
    for (auto& trail : trails_) {
        trail.followed = false;
    }
    world_->for_each<brain_component>([&](ecs::entity, const brain_component& mind) {
        const auto* leader = place_of_(mind.leader_);
        if (leader == nullptr) {
            return;
        }
        auto found = std::ranges::find(trails_, mind.leader_, &leader_trail::leader);
        if (found == trails_.end()) {
            found = trails_.insert(trails_.end(), leader_trail{.leader = mind.leader_});
        }
        found->followed = true;
        auto& points    = found->points;
        if (points.empty() || flat_distance(points.back(), leader->position) >= crowd_.trail_step ||
            std::abs(points.back().y - leader->position.y) >= crowd_.trail_step) {
            points.push_back(leader->position);
            if (points.size() > crowd_.trail_points) {
                points.erase(points.begin());
            }
        }
    });
    std::erase_if(trails_, [](const leader_trail& trail) { return !trail.followed; });
}

auto brain_system::trail_spot_(
    ecs::entity leader, uint32 rank
) const -> std::optional<vec3f> {
    const auto found = std::ranges::find(trails_, leader, &leader_trail::leader);
    if (found == trails_.end() || found->points.empty()) {
        return std::nullopt;
    }
    const auto& points   = found->points;
    const float32 wanted = crowd_.follow_gap * static_cast<float32>(rank + 1);
    float32 gone         = 0.0f;
    for (std::size_t at = points.size() - 1; at > 0; --at) {
        gone += flat_distance(points[at], points[at - 1]);
        if (gone >= wanted) {
            return points[at - 1];
        }
    }
    return points.front();
}

// см. docs/ENGINE.md#следование
auto brain_system::follow_(
    ecs::entity ent, brain_component& mind, float32 delta_time
) const -> brain_wish {
    brain_wish wish;
    const auto* self   = place_of_(ent);
    const auto* leader = place_of_(mind.leader_);
    if (self == nullptr || leader == nullptr) {
        mind.catching_up_ = false;
        return wish;
    }
    const auto& profile = mind.profile_;
    mind.state_         = brain_state::following;

    const vec3f looks{leader->facing.x, 0.0f, leader->facing.z};
    const float32 facing = math::length(looks);
    const vec3f ahead    = facing > math::epsilon ? looks * (1.0f / facing) : vec3f{0.0f, 0.0f, 1.0f};
    const vec3f right{ahead.z, 0.0f, -ahead.x};
    const auto* grid          = world_->system<ecs::world_grid_system>().grid();
    const walker_shape walker = walker_of_(ent);
    const auto walks          = [&](const vec3f& from, const vec3f& to) {
        return grid == nullptr || paths_.walks_straight(*grid, walker, from, to);
    };

    if (const auto* body = world_->try_get<ecs::rigid_body_component>(mind.leader_)) {
        const vec3f going{body->get_velocity().x, 0.0f, body->get_velocity().z};
        const float32 pace = math::length(going);
        const vec3f to{self->position.x - leader->position.x, 0.0f, self->position.z - leader->position.z};
        const vec3f heading = pace > math::epsilon ? going * (1.0f / pace) : ahead;
        const float32 along = math::dot(to, heading);
        const vec3f aside   = to - heading * along;
        const float32 off   = math::length(aside);
        if (pace > leader_moving_pace && along > 0.0f && along < crowd_.yield_range &&
            off < crowd_.follow_lane_width) {
            const vec3f away =
                off > math::epsilon ? aside * (1.0f / off) : vec3f{heading.z, 0.0f, -heading.x};
            const vec3f step = self->position + away * crowd_.yield_aside;
            wish.go_to       = walks(self->position, step)
                ? step
                : self->position + heading * crowd_.yield_range;
            mind.catching_up_ = true;
            return wish;
        }
    }

    const auto spot_free = [&](const vec3f& at) {
        if (!walks(leader->position, at)) {
            return false;
        }
        const float32 gap = crowd_.follow_spot_gap;
        bool free         = true;
        world_->for_each<brain_component>([&](ecs::entity other, const brain_component& theirs) {
            if (other == ent || theirs.leader_ != mind.leader_) {
                return;
            }
            const auto* their = place_of_(other);
            if (theirs.follow_offset_) {
                free = free && flat_distance(leader->position + *theirs.follow_offset_, at) >= gap;
            } else if (their != nullptr) {
                free = free && flat_distance(their->position, at) >= gap;
            }
        });
        return free;
    };
    const auto roll_offset = [&] {
        const float32 arc  = math::radians(crowd_.follow_arc_degrees);
        const float32 span = crowd_.follow_far - crowd_.follow_near;
        for (uint32 attempt = 0; attempt < crowd_.follow_spot_tries; ++attempt) {
            ++mind.follow_rolls_;
            const float32 side  = share_of(ent.index, mind.follow_rolls_ * 2U);
            const float32 far   = share_of(ent.index, mind.follow_rolls_ * 2U + 1U);
            const float32 turn  = (side * 2.0f - 1.0f) * arc;
            const float32 reach = crowd_.follow_near + span * far;
            const vec3f back    = ahead * -std::cos(turn) + right * std::sin(turn);
            const vec3f offset  = back * reach;
            if (spot_free(leader->position + offset)) {
                mind.follow_offset_ = offset;
                return;
            }
        }
        mind.follow_offset_.reset();
    };

    const float32 apart = flat_distance(self->position, leader->position);
    if (!mind.catching_up_ && apart > crowd_.follow_settle_range) {
        mind.catching_up_ = true;
        mind.shuffling_   = false;
        roll_offset();
    }
    if (mind.catching_up_ && mind.follow_offset_ &&
        !walks(leader->position, leader->position + *mind.follow_offset_)) {
        roll_offset();
    }
    std::optional<vec3f> spot;
    if (mind.follow_offset_) {
        spot = leader->position + *mind.follow_offset_;
    } else {
        spot = trail_spot_(mind.leader_, mind.follow_rank_);
    }
    const vec3f place = spot.value_or(leader->position);
    const float32 arrive =
        profile.arrive_range * (mind.shuffling_ ? shuffle_arrive_share : 1.0f);
    if (mind.catching_up_ && flat_distance(self->position, place) < arrive) {
        mind.catching_up_ = false;
        mind.shuffling_   = false;
    }
    if (mind.catching_up_) {
        mind.idle_face_.reset();
        wish.go_to = place;
        return wish;
    }

    // см. docs/ENGINE.md#своя-жизнь-у-ведущего
    const auto roll = [&](uint32 part) {
        return share_of(ent.index, idle_salt + mind.idle_rolls_ * 4U + part);
    };
    const auto between = [](const vec2f& range, float32 share) {
        return range.x + (range.y - range.x) * share;
    };
    mind.idle_left_ -= delta_time;
    mind.shuffle_left_ -= delta_time;
    if (mind.idle_left_ <= 0.0f) {
        ++mind.idle_rolls_;
        mind.idle_left_ = between(crowd_.follow_idle_seconds, roll(0));
        const vec3f out{
            self->position.x - leader->position.x, 0.0f, self->position.z - leader->position.z
        };
        const float32 reach = math::length(out);
        const vec3f outward = reach > math::epsilon ? out * (1.0f / reach) : ahead * -1.0f;
        if (roll(1) < leader_glance_share) {
            mind.idle_face_ = outward * -1.0f;
        } else {
            const float32 turn = (roll(2) * 2.0f - 1.0f) * math::radians(crowd_.follow_arc_degrees);
            const vec3f side{outward.z, 0.0f, -outward.x};
            mind.idle_face_ = outward * std::cos(turn) + side * std::sin(turn);
        }
    }
    if (mind.shuffle_left_ <= 0.0f && mind.follow_offset_) {
        mind.shuffle_left_ = between(crowd_.follow_shuffle_seconds, roll(3));
        const vec3f from   = *mind.follow_offset_;
        const float32 edge = std::cos(math::radians(crowd_.follow_arc_degrees));
        const float32 widest = crowd_.follow_shuffle_range - shortest_shuffle;
        for (uint32 attempt = 0; attempt < crowd_.follow_spot_tries; ++attempt) {
            if (mind.catching_up_) {
                break;
            }
            ++mind.idle_rolls_;
            const float32 bearing = roll(1) * 2.0f * std::numbers::pi_v<float32>;
            const float32 step    = shortest_shuffle + roll(2) * widest;
            const vec3f offset    = from + vec3f{std::cos(bearing), 0.0f, std::sin(bearing)} * step;
            const float32 reach   = math::length(vec3f{offset.x, 0.0f, offset.z});
            const bool in_ring    = reach >= crowd_.follow_near && reach <= crowd_.follow_far;
            const bool behind     =
                reach > math::epsilon && math::dot(offset, ahead * -1.0f) / reach >= edge;
            if (in_ring && behind && spot_free(leader->position + offset)) {
                mind.follow_offset_ = offset;
                mind.catching_up_   = true;
                mind.shuffling_     = true;
            }
        }
    }
    if (mind.idle_face_) {
        wish.face = *mind.idle_face_;
    }
    return wish;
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
    const ecs::grid_voxels field{*grid};
    return !world_->system<ecs::physics_system>().space().cast_ray(&field, from, to, 0).has_value();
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

    // см. docs/ENGINE.md#поворот-мозга
    mind.retarget_left_ = std::max(mind.retarget_left_ - delta_time, 0.0f);
    for (const auto& outcome : blows_) {
        if (outcome.target != ent || outcome.result == blow_result::ignored) {
            continue;
        }
        const bool kept = mind.sees_ && place_of_(mind.target_) != nullptr &&
            outcome.attacker != mind.target_ && mind.retarget_left_ > 0.0f;
        if (const auto* striker = place_of_(outcome.attacker);
            striker != nullptr && striker->side != self->side && !kept) {
            if (outcome.attacker != mind.target_) {
                mind.retarget_left_ = profile.retarget_seconds;
            }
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
                if (other.side == self->side || !within_leash_(mind, other.position)) {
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

    // см. docs/ENGINE.md#следование
    if (mind.target_.is_valid() && !within_leash_(mind, self->position)) {
        mind.target_ = ecs::invalid_entity;
        mind.sees_   = false;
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
        mind.charging_     = false;
    };
    if (self == nullptr || target == nullptr) {
        mind.state_ = brain_state::idle;
        calm();
        return follow_(ent, mind, delta_time);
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

    // см. docs/ENGINE.md#тяжёлый-удар-мозга
    if (mind.charging_) {
        mind.charge_left_ -= delta_time;
        const bool ready  = sword == nullptr || sword->is_charge_ready();
        const bool locked = world_->get<humanoid_component>(ent).is_body_locked();
        const bool aimed  = looks_at(mind.look_yaw_degrees_, self->position, target->position);
        if ((!ready || !aimed) && !locked && mind.charge_left_ > 0.0f) {
            mind.state_ = brain_state::striking;
            wish.charge = true;
            return wish;
        }
        mind.charging_ = false;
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

    // см. docs/ENGINE.md#толпа
    if (!mind.has_token_) {
        mind.state_        = brain_state::waiting;
        mind.combo_owed_   = false;
        mind.retreat_owed_ = false;
        mind.series_       = 0;
        if (swinging || mind.ring_slot_ < 0) {
            return wish;
        }
        const float32 off = flat_distance(mind.ring_anchor_, target->position);
        const bool holds  = mind.ring_anchored_ && mind.anchored_slot_ == mind.ring_slot_ &&
            off > crowd_.ring_range * crowd_.ring_inner_share &&
            off < crowd_.ring_range * crowd_.ring_outer_share;
        if (!holds) {
            if (mind.ring_anchored_) {
                mind.ring_anchored_ = false;
                mind.ring_delay_    = crowd_.ring_delay_seconds +
                    (crowd_.ring_delay_spread * share_of(ent.index, mind.strikes_ + 7U));
            }
            mind.ring_delay_ -= delta_time;
            if (mind.ring_delay_ <= 0.0f) {
                mind.ring_anchor_   = ring_spot_(target->position, mind.ring_slot_, ent);
                mind.ring_anchored_ = true;
                mind.anchored_slot_ = mind.ring_slot_;
            }
        }
        if (mind.ring_anchored_ && flat_distance(self->position, mind.ring_anchor_) > profile.arrive_range) {
            wish.go_to = mind.ring_anchor_;
        }
        return wish;
    }
    mind.ring_anchored_ = false;

    const bool closing = mind.state_ != brain_state::striking && mind.state_ != brain_state::guarding;
    const float32 near = closing ? profile.strike_range : std::max(profile.reach_range, profile.strike_range);
    mind.wait_left_    = std::max(mind.wait_left_ - delta_time, 0.0f);
    const bool level   = std::abs(target->position.y - self->position.y) <= profile.reach_height;
    vec3f goal    = target->position;
    bool in_place = true;
    if (mind.flanks_ && closing && away > math::epsilon) {
        const float32 own = std::atan2(
            self->position.x - target->position.x, self->position.z - target->position.z
        );
        if (std::abs(wrapped(own - mind.approach_yaw_)) > math::radians(crowd_.flank_tolerance_degrees)) {
            in_place = false;
            goal     = target->position +
                vec3f{std::sin(mind.approach_yaw_), 0.0f, std::cos(mind.approach_yaw_)} *
                (profile.strike_range * 0.9f);
        }
    }
    if ((away > near || !level || !in_place) && !swinging) {
        mind.state_ = brain_state::chasing;
        wish.go_to  = goal;
        return wish;
    }

    if (closing) {
        mind.wait_left_ = std::max(mind.wait_left_, profile.first_strike_seconds);
    }
    mind.state_ = brain_state::striking;
    if (swinging) {
        if (mind.combo_owed_ && sword->can_cancel() &&
            looks_at(mind.look_yaw_degrees_, self->position, target->position)) {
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
        mind.has_token_    = false;
        mind.token_rest_   = crowd_.token_rest_seconds;
        ++mind.retreats_;
        wish.back_off = true;
        wish.guard    = shielded;
        return wish;
    }
    if (danger.kind == threat_kind::charge) {
        mind.wait_left_ = std::min(mind.wait_left_, profile.react_seconds);
    }

    // см. docs/ENGINE.md#бой-по-ситуации
    mind.spacing_ = away < profile.keep_range || (mind.spacing_ && away < profile.keep_until_range);
    mind.spacing_seconds_ = mind.spacing_ ? mind.spacing_seconds_ + delta_time : 0.0f;
    if (mind.spacing_ && mind.spacing_seconds_ < profile.keep_seconds) {
        wish.back_off = true;
        wish.guard    = shielded;
        return wish;
    }

    if (mind.wait_left_ <= 0.0f && !world_->get<humanoid_component>(ent).is_body_locked() &&
        looks_at(mind.look_yaw_degrees_, self->position, target->position) &&
        !ally_in_the_way_(*self, *target, profile.ally_lane_width)) {
        ++mind.strikes_;
        wish.opens_attack = true;
        wish.heavy  = profile.heavy_every > 0 && mind.strikes_ % profile.heavy_every == 0;
        wish.strike = !wish.heavy;
        if (wish.heavy && profile.charges_heavy) {
            wish.heavy        = false;
            wish.charge       = true;
            mind.charging_    = true;
            mind.charge_left_ = longest_charge_seconds;
        }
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

// см. docs/ENGINE.md#лучник
// см. docs/ENGINE.md#упреждение
auto brain_system::arc_aim_(
    const seen_fighter& self, const seen_fighter& target, float32 lead_share
) const -> vec3f {
    constexpr float32 chest_height = 16.0f;
    const float32 speed = std::max(world_->system<bow_moves_system>().tuning().bow_full_arrow_speed, 1.0f);
    const float32 pull  = std::abs(world_->system<ecs::physics_system>().get_gravity()) *
        world_->system<projectile_system>().tuning().gravity_scale;

    vec3f drift{0.0f, 0.0f, 0.0f};
    if (const auto* body = world_->try_get<ecs::rigid_body_component>(target.fighter)) {
        drift = vec3f{body->get_velocity().x, 0.0f, body->get_velocity().z} * lead_share;
    }
    vec3f met      = target.position;
    float32 flight = flat_distance(self.position, met) / speed;
    for (int32 pass = 0; pass < 2; ++pass) {
        met    = target.position + drift * flight;
        flight = flat_distance(self.position, met) / speed;
    }
    return met + vec3f{0.0f, chest_height + (0.5f * pull * flight * flight), 0.0f};
}

auto brain_system::fire_line_(
    const vec3f& feet, const seen_fighter& target
) const -> bool {
    constexpr float32 low_hand     = 13.0f;
    constexpr float32 high_hand    = 19.0f;
    constexpr float32 chest_height = 16.0f;
    const vec3f chest = target.position + vec3f{0.0f, chest_height, 0.0f};
    return clear_between_(feet + vec3f{0.0f, low_hand, 0.0f}, chest) &&
        clear_between_(feet + vec3f{0.0f, high_hand, 0.0f}, chest);
}

auto brain_system::fire_spot_near_(
    ecs::entity ent, const seen_fighter& self, const seen_fighter& target, const brain_profile& profile,
    float32 least_range
) const -> std::optional<vec3f> {
    constexpr std::array<float32, 4> steps{40.0f, 80.0f, 130.0f, 190.0f};
    constexpr int32 directions = 8;
    const auto* grid = world_->system<ecs::world_grid_system>().grid();
    if (grid == nullptr) {
        return std::nullopt;
    }
    const walker_shape walker = walker_of_(ent);
    for (const float32 step : steps) {
        for (int32 turn = 0; turn < directions; ++turn) {
            const float32 angle = 2.0f * std::numbers::pi_v<float32> * static_cast<float32>(turn) /
                static_cast<float32>(directions);
            const vec3f wanted = self.position + vec3f{std::sin(angle), 0.0f, std::cos(angle)} * step;
            const auto spot    = paths_.stand_near(*grid, walker, wanted);
            if (!spot) {
                continue;
            }
            const float32 away = flat_distance(*spot, target.position);
            if (away < least_range || away > profile.keep_max_range) {
                continue;
            }
            if (fire_line_(*spot, target)) {
                return spot;
            }
        }
    }
    return std::nullopt;
}

auto brain_system::decide_ranged_(
    ecs::entity ent, brain_component& mind, float32 delta_time
) -> brain_wish {
    brain_wish wish;
    const auto* self   = place_of_(ent);
    const auto* target = place_of_(mind.target_);
    if (self == nullptr || target == nullptr) {
        mind.state_   = brain_state::idle;
        mind.drawing_ = false;
        mind.loosing_ = false;
        return follow_(ent, mind, delta_time);
    }
    const auto& profile = mind.profile_;

    if (!mind.sees_) {
        const float32 left = flat_distance(self->position, mind.last_seen_);
        mind.state_   = brain_state::searching;
        mind.drawing_ = false;
        if (left > math::epsilon) {
            wish.face = mind.last_seen_ - self->position;
        }
        if (left > profile.arrive_range) {
            wish.go_to = mind.last_seen_;
        }
        return wish;
    }

    const float32 away = flat_distance(self->position, target->position);
    if (away > math::epsilon) {
        wish.face = target->position - self->position;
    }
    mind.wait_left_ = std::max(mind.wait_left_ - delta_time, 0.0f);

    const auto* bow  = world_->try_get<bow_moves_component>(ent);
    const auto phase = bow != nullptr ? bow->get_bow_phase() : bow_phase::rest;
    // см. docs/ENGINE.md#лучник-целится-до-выстрела
    if (bow != nullptr && bow->get_ability() != bow_ability::none) {
        wish.aim_at = arc_aim_(*self, *target, profile.lead_share);
        mind.state_ = brain_state::shooting;
        return wish;
    }
    const bool backs_off = away < profile.backpedal_range;
    if (mind.loosing_) {
        wish.back_off = backs_off;
        wish.aim_at = arc_aim_(*self, *target, profile.lead_share);
        mind.state_ = brain_state::shooting;
        if (bow == nullptr || bow->get_arrows_loosed() != mind.loosed_before_ || phase == bow_phase::rest) {
            mind.settle_left_ -= delta_time;
            mind.loosing_ = mind.settle_left_ > 0.0f;
        }
        return wish;
    }
    if (mind.drawing_) {
        wish.aim_at   = arc_aim_(*self, *target, profile.lead_share);
        wish.back_off = backs_off;
        mind.state_   = brain_state::shooting;
        mind.draw_wait_ = phase == bow_phase::rest ? mind.draw_wait_ + delta_time : 0.0f;
        if (bow == nullptr || mind.draw_wait_ > profile.cornered_seconds) {
            mind.drawing_ = false;
            return wish;
        }
        if (phase == bow_phase::holding) {
            mind.aim_left_ -= delta_time;
            if (mind.aim_left_ <= 0.0f) {
                mind.drawing_       = false;
                mind.loosing_       = true;
                mind.loosed_before_ = bow->get_arrows_loosed();
                mind.settle_left_   = profile.follow_through_seconds;
                mind.wait_left_     = profile.shot_pause_seconds;
                ++mind.shots_;
                return wish;
            }
        }
        wish.draw = true;
        return wish;
    }

    // см. docs/ENGINE.md#место-лучника
    mind.closing_ = away > profile.keep_max_range ||
        (mind.closing_ && away > profile.keep_max_range * (1.0f - profile.keep_slack_share));
    if (mind.closing_) {
        mind.state_         = brain_state::chasing;
        mind.has_fire_spot_ = false;
        wish.go_to          = target->position;
        return wish;
    }

    const bool clear_now = fire_line_(self->position, *target);
    if (clear_now == mind.line_clear_) {
        mind.line_flip_seconds_ = 0.0f;
    } else {
        mind.line_flip_seconds_ += delta_time;
        if (mind.line_flip_seconds_ >= (clear_now ? profile.line_found_seconds : profile.line_lost_seconds)) {
            mind.line_clear_        = clear_now;
            mind.line_flip_seconds_ = 0.0f;
        }
    }

    const bool pressed = away < profile.keep_min_range;
    mind.hold_left_    = std::max(mind.hold_left_ - delta_time, 0.0f);
    mind.spot_wait_ -= delta_time;

    const bool can_draw = clear_now && mind.wait_left_ <= 0.0f && phase == bow_phase::rest &&
        bow != nullptr && !ally_in_the_way_(*self, *target, profile.ally_lane_width);
    const auto begin_draw = [&] {
        // см. docs/ENGINE.md#очередь-на-выстрел
        const auto begun = std::ranges::find(
            draws_begun_, mind.target_, &std::pair<ecs::entity, float32>::first
        );
        const float32 gap = crowd_.volley_gap_seconds;
        if (begun != draws_begun_.end() && clock_seconds_ - begun->second < gap) {
            return false;
        }
        if (begun != draws_begun_.end()) {
            begun->second = clock_seconds_;
        } else {
            draws_begun_.emplace_back(mind.target_, clock_seconds_);
        }
        mind.drawing_     = true;
        mind.draw_wait_   = 0.0f;
        mind.aim_left_    = profile.aim_seconds;
        wish.draw         = true;
        wish.opens_attack = true;
        wish.aim_at       = arc_aim_(*self, *target, profile.lead_share);
        return true;
    };
    // см. docs/ENGINE.md#лучник-целится-до-выстрела
    if (backs_off && can_draw) {
        mind.state_         = brain_state::retreating;
        mind.has_fire_spot_ = false;
        if (looks_at(mind.look_yaw_degrees_, self->position, target->position)) {
            wish.back_off = begin_draw();
        }
        return wish;
    }

    const bool walking = mind.has_fire_spot_ &&
        flat_distance(self->position, mind.fire_spot_) >= profile.arrive_range &&
        mind.spot_wait_ > -profile.lost_path_seconds;
    if (walking) {
        mind.state_ = mind.fleeing_ ? brain_state::retreating : brain_state::chasing;
        wish.go_to  = mind.fire_spot_;
        return wish;
    }
    mind.has_fire_spot_ = false;

    const bool wants_room = pressed && mind.hold_left_ <= 0.0f;
    if ((!mind.line_clear_ || wants_room) && mind.spot_wait_ <= 0.0f) {
        mind.spot_wait_ = profile.path_seconds;
        const float32 roomy = profile.keep_min_range * (1.0f + profile.keep_slack_share);
        auto spot           = fire_spot_near_(ent, *self, *target, profile, roomy);
        mind.fleeing_       = spot.has_value() && pressed;
        if (!spot && !mind.line_clear_) {
            spot = fire_spot_near_(ent, *self, *target, profile, 0.0f);
        }
        if (spot) {
            mind.has_fire_spot_ = true;
            mind.fire_spot_     = *spot;
            mind.state_         = mind.fleeing_ ? brain_state::retreating : brain_state::chasing;
            wish.go_to          = *spot;
            return wish;
        }
        if (mind.line_clear_) {
            mind.hold_left_ = profile.hold_seconds;
        }
    }
    if (!mind.line_clear_) {
        mind.state_ = brain_state::chasing;
        wish.go_to  = target->position;
        return wish;
    }

    mind.state_ = brain_state::shooting;
    if (can_draw && looks_at(mind.look_yaw_degrees_, self->position, target->position)) {
        static_cast<void>(begin_draw());
    }
    return wish;
}

auto brain_system::walker_of_(
    ecs::entity ent
) const -> walker_shape {
    walker_shape walker;
    if (const auto* box = ecs::body_box_of(*world_, ent)) {
        walker.half_width = box->size.x * 0.5f;
        walker.height     = box->size.y;
    }
    if (const auto* legs = world_->try_get<ecs::character_controller_component>(ent)) {
        walker.leg_voxels = legs->get_leg_voxels();
    }

    // см. docs/ENGINE.md#прыжок-и-спуск
    const auto* grid = world_->system<ecs::world_grid_system>().grid();
    const auto* mind = world_->try_get<brain_component>(ent);
    if (grid != nullptr && mind != nullptr) {
        const float32 unit    = static_cast<float32>(grid->world_units_per_voxel());
        const float32 impulse = world_->system<humanoid_system>().tuning().jump_impulse;
        const float32 pull    = std::abs(world_->system<ecs::physics_system>().get_gravity());
        const float32 rise    = pull > math::epsilon ? (impulse * impulse) / (2.0f * pull) : 0.0f;
        if (mind->profile_.jumps) {
            walker.jump_voxels =
                std::max(static_cast<int32>(std::floor((rise - mind->profile_.jump_clearance) / unit)), 0);
        }
        walker.drop_voxels = static_cast<int32>(std::floor(mind->profile_.drop_height / unit));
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
    const float32 shift = mind.path_short_ ? 4.0f : 1.5f;
    const bool moved    = flat_distance(mind.path_goal_, goal) > unit * shift ||
        std::abs(mind.path_goal_.y - goal.y) > unit;
    if ((!mind.path_known_ || mind.path_wait_ <= 0.0f || moved) && searches_left_ > 0 &&
        !searching_.is_valid()) {
        --searches_left_;
        const bool was_known = mind.path_known_;
        mind.path_known_     = true;
        mind.path_wait_      = mind.profile_.path_seconds;
        mind.path_goal_      = goal;
        if (paths_.walks_straight(*grid, walker, self->position, goal)) {
            mind.path_direct_ = true;
            mind.path_short_  = false;
            mind.path_at_     = 0;
            mind.path_.clear();
        } else if (paths_.begin(*grid, walker, self->position, goal)) {
            mind.path_direct_ = mind.path_direct_ || !was_known;
            searching_        = ent;
            run_search_();
        } else {
            mind.path_direct_ = false;
            mind.path_short_  = true;
            mind.path_at_     = 0;
            mind.path_wait_   = mind.profile_.lost_path_seconds;
            mind.path_.clear();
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
    bool leaps = false;
    note_crowd_(ent);
    if (wish.go_to) {
        aim = way_to_(ent, mind, *wish.go_to, delta_time);
    } else {
        mind.path_known_ = false;
    }

    const auto* self = place_of_(ent);
    paths_.set_crowd({});
    std::optional<float32> wanted_yaw;
    float32 pace = 0.0f;
    bool sharp   = false;
    if (aim && self != nullptr && flat_distance(self->position, *aim) > math::epsilon) {
        const float32 run = flat_distance(self->position, *aim);
        vec3f heading{(aim->x - self->position.x) / run, 0.0f, (aim->z - self->position.z) / run};

        // см. docs/ENGINE.md#толпа
        vec3f push{0.0f, 0.0f, 0.0f};
        for (const auto& other : seen_) {
            if (other.side != self->side || other.fighter == ent) {
                continue;
            }
            const float32 near = flat_distance(other.position, self->position);
            if (near > math::epsilon && near < crowd_.separation_range) {
                const float32 press = (1.0f - (near / crowd_.separation_range)) / near;
                push = push + vec3f{
                    self->position.x - other.position.x, 0.0f, self->position.z - other.position.z
                } * press;
            }
        }
        const vec3f mixed    = heading + push * crowd_.separation_weight;
        const float32 length = math::length(mixed);
        const auto* grid     = world_->system<ecs::world_grid_system>().grid();
        if (length > math::epsilon && math::dot(mixed, heading) / length > 0.2f) {
            const vec3f aside = mixed * (1.0f / length);
            const float32 unit =
                grid != nullptr ? static_cast<float32>(grid->world_units_per_voxel()) : 0.0f;
            if (grid == nullptr || math::length(push) <= math::epsilon ||
                paths_.walks_straight(*grid, walker_of_(ent), self->position, self->position + aside * unit)) {
                heading = aside;
            }
        }
        wanted_yaw = math::degrees(std::atan2(heading.x, heading.z));
        pace       = pace_behind_(ent, mind, *self, heading, delta_time);
        sharp      = grid != nullptr && !mind.path_direct_ &&
            run < static_cast<float32>(grid->world_units_per_voxel());

        // см. docs/ENGINE.md#прыжок-и-спуск
        if (grid != nullptr && !mind.path_direct_) {
            const float32 unit = static_cast<float32>(grid->world_units_per_voxel());
            const float32 legs = walker_of_(ent).leg_voxels * unit;
            const auto* body   = world_->try_get<ecs::rigid_body_component>(ent);
            leaps = aim->y - self->position.y > legs + (unit * 0.25f) && run < unit * 1.75f &&
                body != nullptr && body->is_grounded();
        }
    } else if (wish.face) {
        wanted_yaw = math::degrees(std::atan2(wish.face->x, wish.face->z));
    }
    mind.look_pitch_degrees_ = 0.0f;
    if (wish.aim_at && self != nullptr && !wish.go_to) {
        constexpr float32 eye_above_feet = 30.0f;
        const vec3f from = self->position + vec3f{0.0f, eye_above_feet, 0.0f};
        const vec3f line = *wish.aim_at - from;
        const float32 flat = std::sqrt((line.x * line.x) + (line.z * line.z));
        if (flat > math::epsilon) {
            wanted_yaw               = math::degrees(std::atan2(line.x, line.z));
            mind.look_pitch_degrees_ = math::degrees(std::atan2(line.y, flat));
        }
    }
    // см. docs/ENGINE.md#поворот-мозга
    if (wanted_yaw) {
        const float32 turn = *wanted_yaw - mind.look_yaw_degrees_;
        const float32 left = math::degrees(wrapped(math::radians(turn)));
        const float32 step = mind.profile_.turn_degrees_per_second * delta_time;
        mind.look_yaw_degrees_ = sharp || std::abs(left) <= step
            ? *wanted_yaw
            : mind.look_yaw_degrees_ + (left > 0.0f ? step : -step);
        if (pace > 0.0f) {
            const float32 still = math::radians(*wanted_yaw - mind.look_yaw_degrees_);
            frame.move_forward  = pace * std::max(std::cos(still), min_turning_pace);
        }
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
    frame.look_yaw_degrees   = mind.look_yaw_degrees_;
    frame.look_pitch_degrees = mind.look_pitch_degrees_;

    input_action_mask held = 0;
    if (wish.draw) {
        held |= action_bit(input_action::attack);
    }
    if (wish.guard) {
        held |= action_bit(input_action::block);
    }
    if (wish.strike) {
        held |= action_bit(input_action::attack);
    }
    if (wish.heavy) {
        held |= action_bit(input_action::ability_1);
    }
    if (wish.charge) {
        held |= action_bit(input_action::attack);
    }
    if (wish.skill) {
        held |= action_bit(*wish.skill);
    }
    if (wish.dodge_from && self != nullptr) {
        const vec3f from{
            self->position.x - wish.dodge_from->x, 0.0f, self->position.z - wish.dodge_from->z
        };
        const float32 length = math::length(from);
        const vec3f away =
            length > math::epsilon ? from * (1.0f / length) : vec3f{0.0f, 0.0f, -1.0f};
        const vec3f left{-away.z, 0.0f, away.x};
        const auto* grid   = world_->system<ecs::world_grid_system>().grid();
        const float32 unit =
            grid != nullptr ? static_cast<float32>(grid->world_units_per_voxel()) : 0.0f;
        const vec3f aside = self->position + left * (unit * 3.0f);
        const bool room   = grid == nullptr ||
            paths_.walks_straight(*grid, walker_of_(ent), self->position, aside);
        const vec3f way     = room ? left : left * -1.0f;
        const float32 yaw   = math::radians(frame.look_yaw_degrees);
        frame.move_forward  = (way.x * std::sin(yaw)) + (way.z * std::cos(yaw));
        frame.move_right    = (way.x * std::cos(yaw)) - (way.z * std::sin(yaw));
        held |= action_bit(input_action::dodge);
    }
    if (leaps) {
        held |= action_bit(input_action::jump);
    }
    frame.held     = held;
    frame.pressed  = held & ~mind.held_;
    frame.released = mind.held_ & ~held;
    mind.held_     = held;
    return frame;
}

// см. docs/ENGINE.md#способности-мозга
auto brain_system::choose_skill_(
    ecs::entity ent, brain_component& mind, brain_wish& wish, float32 delta_time
) const -> void {
    mind.skill_wait_      = std::max(mind.skill_wait_ - delta_time, 0.0f);
    mind.dodge_rest_left_ = std::max(mind.dodge_rest_left_ - delta_time, 0.0f);
    const auto& profile = mind.profile_;
    const auto* self    = place_of_(ent);
    const auto* target  = place_of_(mind.target_);
    if (profile.skills.empty() || mind.skill_wait_ > 0.0f || self == nullptr || target == nullptr ||
        !mind.sees_ || world_->get<humanoid_component>(ent).is_body_locked()) {
        return;
    }
    const ability_states held = abilities_of(*world_, ent);
    const auto* dodge         = world_->try_get<dodge_component>(ent);
    const auto* grid          = world_->system<ecs::world_grid_system>().grid();
    const float32 away        = flat_distance(self->position, target->position);
    const vec3f toward{
        target->position.x - self->position.x, 0.0f, target->position.z - self->position.z
    };

    const auto enemies = [&](auto&& each) {
        for (const auto& other : seen_) {
            if (other.side != self->side) {
                each(other);
            }
        }
    };
    const auto within = [&](const seen_fighter& other, float32 least, float32 most) {
        const float32 gap = flat_distance(self->position, other.position);
        return gap >= least && gap <= most;
    };

    const bool attacks = wish.opens_attack || wish.draw;
    for (const brain_skill& skill : profile.skills) {
        if (skill.instead_of_strike && !attacks) {
            continue;
        }
        const bool dodges = skill.ability == dodge_skill;
        std::optional<ability_slot> slot;
        if (dodges) {
            const float32 segment = world_->system<dodge_system>().tuning().stamina_segment;
            if (dodge == nullptr || dodge->is_mid_dodge() || dodge->get_stamina() < segment ||
                mind.dodge_rest_left_ > 0.0f) {
                continue;
            }
        } else {
            const auto found = std::ranges::find(held, skill.ability, &ability_state::name);
            if (found == held.end() || !found->is_ready()) {
                continue;
            }
            slot = static_cast<ability_slot>(std::distance(held.begin(), found));
        }

        const seen_fighter* about = target;
        bool holds                = false;
        switch (skill.cue) {
            case skill_cue::fighting:
                holds = mind.state_ == brain_state::striking ||
                    mind.state_ == brain_state::shooting || mind.state_ == brain_state::guarding;
                break;
            case skill_cue::target_within:
                holds = within(*target, skill.least_range, skill.most_range) &&
                    (grid == nullptr || paths_.walks_straight(
                                            *grid, walker_of_(ent), self->position, target->position
                                        ));
                break;
            case skill_cue::crowd_near: {
                uint32 near = 0;
                enemies([&](const seen_fighter& other) {
                    near += within(other, 0.0f, skill.most_range) ? 1 : 0;
                });
                holds = near >= skill.crowd;
                break;
            }
            case skill_cue::crowd_ahead: {
                const float32 length = math::length(toward);
                const float32 edge   = std::cos(math::radians(skill.half_degrees));
                uint32 ahead         = 0;
                enemies([&](const seen_fighter& other) {
                    const vec3f to{
                        other.position.x - self->position.x, 0.0f,
                        other.position.z - self->position.z
                    };
                    const float32 gap = math::length(to);
                    if (length > math::epsilon && gap > math::epsilon &&
                        within(other, skill.least_range, skill.most_range) &&
                        math::dot(to, toward) / (gap * length) >= edge) {
                        ++ahead;
                    }
                });
                holds = ahead >= skill.crowd;
                break;
            }
            case skill_cue::target_guarding: {
                const auto* guard = world_->try_get<guard_component>(target->fighter);
                holds = guard != nullptr && guard->is_raised() && away <= skill.most_range;
                break;
            }
            case skill_cue::enemy_close: {
                float32 nearest = skill.most_range;
                enemies([&](const seen_fighter& other) {
                    const float32 gap = flat_distance(self->position, other.position);
                    if (gap <= nearest) {
                        nearest = gap;
                        about   = &other;
                        holds   = true;
                    }
                });
                break;
            }
            // см. docs/ENGINE.md#уклонение-мозга
            case skill_cue::blow_coming:
            case skill_cue::heavy_coming: {
                const bool heavy_only = skill.cue == skill_cue::heavy_coming;
                enemies([&](const seen_fighter& other) {
                    if (holds) {
                        return;
                    }
                    const threat danger = threat_from_(*self, other, profile);
                    const auto* sword   = world_->try_get<sword_moves_component>(other.fighter);
                    const auto* bow     = world_->try_get<bow_moves_component>(other.fighter);
                    const bool warns    = sword != nullptr && sword->is_warning() &&
                        flat_distance(self->position, other.position) <= profile.threat_range;
                    const bool heavy    = danger.kind == threat_kind::charge || warns;
                    const bool loosing  = danger.kind != threat_kind::shot ||
                        (bow != nullptr && bow->get_bow_phase() == bow_phase::holding);
                    if (!(heavy || (!heavy_only && danger.kind != threat_kind::none && loosing))) {
                        return;
                    }
                    const uint32 id = danger.id != 0 ? danger.id : sword->get_swing_count() + 1;
                    if (share_of(id, ent.index) < profile.dodge_share) {
                        about = &other;
                        holds = true;
                    }
                });
                break;
            }
        }
        if (!holds) {
            continue;
        }

        if (skill.instead_of_strike) {
            wish.strike      = false;
            wish.heavy       = false;
            wish.charge      = false;
            wish.draw        = false;
            mind.charging_   = false;
            mind.drawing_    = false;
            mind.combo_owed_ = false;
        }
        if (dodges) {
            wish.dodge_from       = about->position;
            mind.dodge_rest_left_ = profile.dodge_rest_seconds;
        } else {
            wish.go_to.reset();
            wish.face = about->position - self->position;
            if (profile.behavior == brain_behavior::ranged) {
                wish.aim_at = arc_aim_(*self, *about, profile.lead_share);
            }
            // см. docs/ENGINE.md#поворот-мозга
            if (skill.cue != skill_cue::fighting &&
                !looks_at(mind.look_yaw_degrees_, self->position, about->position)) {
                return;
            }
            wish.skill = action_of(*slot);
        }
        mind.skill_wait_ = skill_pause_seconds;
        ++mind.skills_used_;
        return;
    }
}

// см. docs/ENGINE.md#толпа
auto brain_system::ring_spot_(
    const vec3f& centre, int32 slot, ecs::entity brain
) const -> vec3f {
    const float32 sector = 2.0f * std::numbers::pi_v<float32> /
        static_cast<float32>(std::max(crowd_.ring_slots, 1U));
    const float32 turn   = (sector * static_cast<float32>(slot)) +
        (sector * 0.6f * (share_of(brain.index, 1U) - 0.5f));
    const float32 reach  = crowd_.ring_range * (0.85f + (0.35f * share_of(brain.index, 2U)));
    return centre + vec3f{std::sin(turn), 0.0f, std::cos(turn)} * reach;
}

auto brain_system::note_crowd_(
    ecs::entity ent
) -> void {
    standing_.clear();
    if (const auto* self = place_of_(ent)) {
        for (const auto& other : seen_) {
            if (other.side == self->side && other.fighter != ent) {
                standing_.push_back(other.position);
            }
        }
    }
    paths_.set_crowd(standing_);
}

auto brain_system::share_turns_(
    float32 delta_time
) -> void {
    claims_.clear();
    world_->for_each<brain_component>([&](ecs::entity ent, brain_component& mind) {
        mind.token_rest_   = std::max(mind.token_rest_ - delta_time, 0.0f);
        const auto* self   = place_of_(ent);
        const auto* target = place_of_(mind.target_);
        if (self == nullptr || target == nullptr || !mind.sees_ ||
            mind.profile_.behavior != brain_behavior::melee) {
            mind.has_token_ = false;
            mind.ring_slot_ = -1;
            return;
        }
        claims_.push_back({
            &mind, ent, mind.target_, self->position, target->position,
            flat_distance(self->position, target->position),
        });
    });

    const float32 keeps_within = crowd_.ring_range * 0.8f;
    std::ranges::sort(claims_, [keeps_within](const turn_claim& a, const turn_claim& b) {
        if (a.target != b.target) {
            return a.target.index < b.target.index;
        }
        const bool a_keeps = a.mind->has_token_ && a.away < keeps_within;
        const bool b_keeps = b.mind->has_token_ && b.away < keeps_within;
        if (a_keeps != b_keeps) {
            return a_keeps;
        }
        const bool a_rests = a.mind->token_rest_ > 0.0f;
        const bool b_rests = b.mind->token_rest_ > 0.0f;
        if (a_rests != b_rests) {
            return b_rests;
        }
        if (a.away != b.away) {
            return a.away < b.away;
        }
        return a.brain.index < b.brain.index;
    });

    const auto slots = static_cast<int32>(std::clamp(crowd_.ring_slots, 1U, 31U));
    turns_.clear();
    for (std::size_t first = 0; first < claims_.size();) {
        std::size_t last = first;
        while (last < claims_.size() && claims_[last].target == claims_[first].target) {
            ++last;
        }

        uint32 granted = 0;
        uint32 taken   = 0;
        std::array<float32, 8> sides{};
        const float32 spread = math::radians(crowd_.attack_spread_degrees);
        for (std::size_t at = first; at < last; ++at) {
            auto& mind      = *claims_[at].mind;
            mind.has_token_ = granted < crowd_.attackers_per_target;
            if (mind.has_token_) {
                const vec3f from = claims_[at].position - claims_[at].target_position;
                float32 side      = std::atan2(from.x, from.z);
                const bool chosen = mind.flanks_;
                mind.flanks_      = false;
                for (uint32 before = 0; before < granted && before < sides.size(); ++before) {
                    const float32 apart = wrapped(side - sides[before]);
                    if (std::abs(apart) < spread) {
                        const float32 lean = chosen ? wrapped(mind.approach_yaw_ - sides[before]) : apart;
                        side         = sides[before] + (lean >= 0.0f ? spread : -spread);
                        mind.flanks_ = true;
                    }
                }
                mind.approach_yaw_ = side;
                if (granted < sides.size()) {
                    sides[granted] = side;
                }
                ++granted;
                mind.ring_slot_ = -1;
            } else if (mind.ring_slot_ >= 0 && mind.ring_slot_ < slots &&
                       (taken & (1U << mind.ring_slot_)) == 0) {
                taken |= 1U << mind.ring_slot_;
            } else {
                mind.ring_slot_ = -1;
            }
        }
        for (std::size_t at = first; at < last; ++at) {
            auto& mind = *claims_[at].mind;
            if (mind.has_token_ || mind.ring_slot_ >= 0) {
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
                        ring_spot_(claims_[at].target_position, slot, claims_[at].brain)
                    );
                if (away < nearest) {
                    nearest         = away;
                    mind.ring_slot_ = slot;
                }
            }
            if (mind.ring_slot_ >= 0) {
                taken |= 1U << mind.ring_slot_;
            }
        }
        turns_.push_back({.target = claims_[first].target, .taken = granted});
        first = last;
    }
    spread_waiting_(delta_time);
}

// см. docs/ENGINE.md#толпа
auto brain_system::spread_waiting_(
    float32 delta_time
) -> void {
    const auto turns_on = [&](ecs::entity target) {
        return std::ranges::find(turns_, target, &target_turns::target);
    };
    for (const turn_claim& claim : claims_) {
        auto& mind = *claim.mind;
        if (mind.has_token_) {
            mind.token_wait_ = 0.0f;
            continue;
        }
        mind.token_wait_ += delta_time;
        if (mind.token_wait_ < crowd_.wait_before_switch_seconds) {
            continue;
        }
        mind.token_wait_ = 0.0f;
        const auto* self = place_of_(claim.brain);
        const seen_fighter* free = nullptr;
        float32 nearest          = std::numeric_limits<float32>::max();
        for (const auto& other : seen_) {
            const auto turns = turns_on(other.fighter);
            if (other.side == self->side || other.fighter == claim.target ||
                (turns != turns_.end() && turns->taken >= crowd_.attackers_per_target) ||
                !within_leash_(mind, other.position)) {
                continue;
            }
            const float32 away = flat_distance(self->position, other.position);
            if (away < nearest && notices_(*self, other, mind.profile_, false)) {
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
        mind.target_         = free->fighter;
        mind.last_seen_      = free->position;
        mind.unseen_seconds_ = 0.0f;
        mind.ring_slot_      = -1;
    }
}

// см. docs/ENGINE.md#строй
auto brain_system::pace_behind_(
    ecs::entity ent, brain_component& mind, const seen_fighter& self, const vec3f& heading,
    float32 delta_time
) const -> float32 {
    constexpr float32 moving_speed = 10.0f;
    constexpr float32 same_way     = 0.5f;
    constexpr float32 slowest_pace = 0.15f;

    float32 nearest = crowd_.follow_gap;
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
        if (aside > crowd_.follow_lane_width) {
            continue;
        }
        const auto* body = world_->try_get<ecs::rigid_body_component>(other.fighter);
        if (body == nullptr) {
            continue;
        }
        const vec3f speed{body->get_velocity().x, 0.0f, body->get_velocity().z};
        const float32 pace = math::length(speed);
        if (pace < moving_speed || math::dot(speed, heading) / pace < same_way) {
            continue;
        }
        nearest = ahead;
    }

    if (nearest >= crowd_.follow_gap) {
        mind.follow_wait_ = std::min(mind.follow_wait_ + delta_time, 0.0f);
        return 1.0f;
    }
    if (mind.follow_wait_ < 0.0f) {
        mind.follow_wait_ += delta_time;
        return 1.0f;
    }

    const float32 room = crowd_.follow_gap - crowd_.follow_close_gap;
    const float32 pace = room > math::epsilon ? (nearest - crowd_.follow_close_gap) / room : 0.0f;
    if (pace >= slowest_pace) {
        mind.follow_wait_ = 0.0f;
        return std::min(pace, 1.0f);
    }
    mind.follow_wait_ += delta_time;
    if (mind.follow_wait_ >= crowd_.follow_patience_seconds) {
        mind.follow_wait_ = -crowd_.follow_push_seconds;
    }
    return 0.0f;
}

// см. docs/ENGINE.md#поиск-по-частям
auto brain_system::run_search_() -> void {
    const auto* grid = world_->system<ecs::world_grid_system>().grid();
    auto* mind       = world_->try_get<brain_component>(searching_);
    if (grid == nullptr || mind == nullptr) {
        searching_ = {};
        return;
    }
    if (nodes_left_ == 0) {
        return;
    }

    const uint32 before = paths_.get_last_expanded();
    const auto outcome  = paths_.advance(*grid, nodes_left_, found_path_);
    nodes_left_ -= std::min(nodes_left_, paths_.get_last_expanded() - before);
    if (!outcome) {
        return;
    }

    searching_ = {};
    mind->path_.assign(found_path_.begin(), found_path_.end());
    mind->path_at_     = 0;
    mind->path_direct_ = false;
    mind->path_short_  = *outcome != path_outcome::reached;
    if (mind->path_short_) {
        mind->path_wait_ = mind->profile_.lost_path_seconds;
    }
}

auto brain_system::update(
    float32 delta_time
) -> void {
    blows_ = world_->tick_events<blow_outcome>(blow_cursor_);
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

    lay_trails_();
    world_->for_each<brain_component, control_component>(
        [&](ecs::entity ent, brain_component& mind, const control_component&) {
            if (!world_->has<surface_placement_component>(ent)) {
                sense_(ent, mind, delta_time);
            }
        }
    );
    share_turns_(delta_time);

    frames_.clear();
    clock_seconds_ += delta_time;
    std::erase_if(draws_begun_, [&](const auto& begun) {
        return clock_seconds_ - begun.second > crowd_.volley_gap_seconds * 4.0f;
    });
    searches_left_ = searches_per_tick;
    nodes_left_    = nodes_per_tick;
    if (searching_.is_valid()) {
        run_search_();
    }
    world_->for_each<brain_component, control_component>(
        [&](ecs::entity ent, brain_component& mind, const control_component&) {
            if (world_->has<surface_placement_component>(ent)) {
                return;
            }
            brain_wish wish;
            switch (mind.profile_.behavior) {
                case brain_behavior::melee:
                    wish = decide_melee_(ent, mind, delta_time);
                    break;
                case brain_behavior::ranged:
                    wish = decide_ranged_(ent, mind, delta_time);
                    break;
            }
            choose_skill_(ent, mind, wish, delta_time);
            frames_.push_back({ent, steer_(ent, mind, wish, delta_time)});
        }
    );

    auto& control = world_->system<control_system>();
    for (const auto& written : frames_) {
        control.submit(written.fighter, written.frame);
    }
}

}  // namespace vw::game
