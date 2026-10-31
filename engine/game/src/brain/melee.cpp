module vw.game;

import std;
import vw.core;
import vw.ecs;
import vw.world;
import vw.physics;

namespace vw::game {
namespace {

constexpr float32 longest_charge_seconds = 2.5f;

}  // namespace

// см. docs/architecture/game-ai.md#ии-и-арена
auto melee_tactic::decide(
    brain_context& context, ecs::entity ent, brain_component& mind, float32 delta_time
) -> brain_wish {
    brain_wish wish;
    const auto* self   = context.place_of(ent);
    const auto* target = context.place_of(mind.sight.target);
    const auto calm    = [&] {
        mind.melee.guard_left   = 0.0f;
        mind.melee.retreat_left = 0.0f;
        mind.melee.threat_id    = 0;
        mind.melee.combo_owed   = false;
        mind.melee.retreat_owed = false;
        mind.melee.charging     = false;
    };
    if (self == nullptr || target == nullptr) {
        mind.state = brain_state::idle;
        calm();
        return context.follow_leader(ent, mind, delta_time);
    }

    const auto& profile = mind.profile;
    const auto* sword   = context.world().try_get<sword_moves_component>(ent);
    const bool swinging = sword != nullptr && sword->is_swinging();

    // см. docs/architecture/game-ai.md#ии-и-арена
    if (!mind.sight.sees) {
        const float32 left = brain_context::flat_distance(self->position, mind.sight.last_seen);
        mind.state = brain_state::searching;
        calm();
        if (left > math::epsilon) {
            wish.face = mind.sight.last_seen - self->position;
        }
        if (left > profile.legs.arrive_range && !swinging) {
            wish.go_to = mind.sight.last_seen;
        }
        return wish;
    }

    const float32 away = brain_context::flat_distance(self->position, target->position);
    if (away > math::epsilon) {
        wish.face = target->position - self->position;
    }

    // см. docs/architecture/game-ai.md#ии-и-арена
    if (mind.melee.charging) {
        mind.melee.charge_left -= delta_time;
        const bool ready  = sword == nullptr || sword->is_charge_ready();
        const bool locked = context.world().get<body_status_component>(ent).body_locked;
        const bool aimed  = brain_context::looks_at(mind.look_yaw_degrees, self->position, target->position);
        if ((!ready || !aimed) && !locked && mind.melee.charge_left > 0.0f) {
            mind.state = brain_state::striking;
            wish.charge = true;
            return wish;
        }
        mind.melee.charging = false;
    }

    // см. docs/architecture/game-ai.md#ии-и-арена
    const auto* guard   = context.world().try_get<guard_component>(ent);
    const bool shielded = guard != nullptr && !guard->broken;
    const threat danger = context.threat_from(*self, *target, profile);
    if (danger.kind == threat_kind::none) {
        mind.melee.threat_id = 0;
    } else if (danger.kind != threat_kind::charge && shielded && !swinging) {
        if (mind.melee.threat_id != danger.id) {
            const uint32 mixed     = (danger.id * 2654435761U) ^ (ent.index * 40503U);
            mind.melee.threat_id   = danger.id;
            mind.melee.react_left  = profile.melee.react_seconds;
            mind.melee.guards_this = static_cast<float32>(mixed % 1000U) < profile.melee.guard_share * 1000.0f;
            mind.melee.guards += mind.melee.guards_this ? 1 : 0;
        }
        if (mind.melee.guards_this) {
            mind.melee.react_left -= delta_time;
            if (mind.melee.react_left <= 0.0f) {
                mind.melee.guard_walks = danger.kind == threat_kind::shot;
                mind.melee.guard_left  = mind.melee.guard_walks ? profile.melee.guard_linger_seconds
                                                      : profile.melee.strike_linger_seconds;
                mind.state = brain_state::guarding;
                wish.guard = true;
                if (mind.melee.guard_walks && away > profile.melee.strike_range) {
                    wish.go_to = target->position;
                }
                return wish;
            }
        }
    }
    if (mind.melee.guard_left > 0.0f) {
        mind.melee.guard_left -= delta_time;
        mind.state = brain_state::guarding;
        wish.guard = true;
        if (mind.melee.guard_walks && away > profile.melee.strike_range) {
            wish.go_to = target->position;
        }
        return wish;
    }

    if (mind.melee.retreat_left > 0.0f) {
        mind.melee.retreat_left -= delta_time;
        if (away < profile.melee.retreat_range) {
            mind.state    = brain_state::retreating;
            wish.back_off = true;
            wish.guard    = shielded;
            return wish;
        }
        mind.melee.retreat_left = 0.0f;
    }

    // см. docs/architecture/game-ai.md#ии-и-арена
    if (!mind.crowd.has_token) {
        mind.state              = brain_state::waiting;
        mind.melee.combo_owed   = false;
        mind.melee.retreat_owed = false;
        mind.melee.series       = 0;
        if (swinging || mind.crowd.ring_slot < 0) {
            return wish;
        }
        const float32 off = brain_context::flat_distance(mind.crowd.ring_anchor, target->position);
        const bool holds  = mind.crowd.ring_anchored && mind.crowd.anchored_slot == mind.crowd.ring_slot &&
            off > context.crowd().ring.ring_range * context.crowd().ring.ring_inner_share &&
            off < context.crowd().ring.ring_range * context.crowd().ring.ring_outer_share;
        if (!holds) {
            if (mind.crowd.ring_anchored) {
                mind.crowd.ring_anchored = false;
                mind.crowd.ring_delay    = context.crowd().ring.ring_delay_seconds +
                    (context.crowd().ring.ring_delay_spread * brain_context::share_of(ent.index, mind.melee.strikes + 7U));
            }
            mind.crowd.ring_delay -= delta_time;
            if (mind.crowd.ring_delay <= 0.0f) {
                mind.crowd.ring_anchor   = context.ring_spot(target->position, mind.crowd.ring_slot, ent);
                mind.crowd.ring_anchored = true;
                mind.crowd.anchored_slot = mind.crowd.ring_slot;
            }
        }
        if (mind.crowd.ring_anchored && brain_context::flat_distance(self->position, mind.crowd.ring_anchor) > profile.legs.arrive_range) {
            wish.go_to = mind.crowd.ring_anchor;
        }
        return wish;
    }
    mind.crowd.ring_anchored = false;

    const bool closing   = mind.state != brain_state::striking && mind.state != brain_state::guarding;
    const float32 near   = closing ? profile.melee.strike_range : std::max(profile.melee.reach_range, profile.melee.strike_range);
    mind.melee.wait_left = std::max(mind.melee.wait_left - delta_time, 0.0f);
    const bool level     = std::abs(target->position.y - self->position.y) <= profile.melee.reach_height;
    vec3f goal           = target->position;
    bool in_place        = true;
    if (mind.crowd.flanks && closing && away > math::epsilon) {
        const float32 own = std::atan2(
            self->position.x - target->position.x, self->position.z - target->position.z
        );
        if (std::abs(brain_context::wrapped(own - mind.crowd.approach_yaw)) > math::radians(context.crowd().ring.flank_tolerance_degrees)) {
            in_place = false;
            goal     = target->position +
                vec3f{std::sin(mind.crowd.approach_yaw), 0.0f, std::cos(mind.crowd.approach_yaw)} *
                (profile.melee.strike_range * 0.9f);
        }
    }
    if ((away > near || !level || !in_place) && !swinging) {
        mind.state = brain_state::chasing;
        wish.go_to = goal;
        return wish;
    }

    if (closing) {
        mind.melee.wait_left = std::max(mind.melee.wait_left, profile.melee.first_strike_seconds);
    }
    mind.state = brain_state::striking;
    if (swinging) {
        if (mind.melee.combo_owed && sword->can_cancel() &&
            brain_context::looks_at(mind.look_yaw_degrees, self->position, target->position)) {
            mind.melee.combo_owed = false;
            wish.strike           = true;
        }
        return wish;
    }
    mind.melee.combo_owed = false;
    if (mind.melee.retreat_owed) {
        mind.melee.retreat_owed = false;
        mind.melee.retreat_left = profile.melee.retreat_seconds;
        mind.state              = brain_state::retreating;
        mind.crowd.has_token    = false;
        mind.crowd.token_rest   = context.crowd().tokens.token_rest_seconds;
        ++mind.melee.retreats;
        wish.back_off = true;
        wish.guard    = shielded;
        return wish;
    }
    if (danger.kind == threat_kind::charge) {
        mind.melee.wait_left = std::min(mind.melee.wait_left, profile.melee.react_seconds);
    }

    // см. docs/architecture/game-ai.md#ии-и-арена
    mind.melee.spacing = away < profile.melee.keep_range || (mind.melee.spacing && away < profile.melee.keep_until_range);
    mind.melee.spacing_seconds = mind.melee.spacing ? mind.melee.spacing_seconds + delta_time : 0.0f;
    if (mind.melee.spacing && mind.melee.spacing_seconds < profile.melee.keep_seconds) {
        wish.back_off = true;
        wish.guard    = shielded;
        return wish;
    }

    if (mind.melee.wait_left <= 0.0f && !context.world().get<body_status_component>(ent).body_locked &&
        brain_context::looks_at(mind.look_yaw_degrees, self->position, target->position) &&
        !context.ally_in_the_way(*self, *target, profile.ally_lane_width)) {
        ++mind.melee.strikes;
        wish.opens_attack = true;
        wish.heavy        = profile.melee.heavy_every > 0 && mind.melee.strikes % profile.melee.heavy_every == 0;
        wish.strike       = !wish.heavy;
        if (wish.heavy && profile.melee.charges_heavy) {
            wish.heavy             = false;
            wish.charge            = true;
            mind.melee.charging    = true;
            mind.melee.charge_left = longest_charge_seconds;
        }
        if (wish.strike) {
            ++mind.melee.plain_strikes;
            mind.melee.combo_owed = profile.melee.combo_every > 0 && mind.melee.plain_strikes % profile.melee.combo_every == 0;
        }
        mind.melee.wait_left = profile.melee.strike_pause_seconds;
        if (profile.melee.retreat_every > 0 && ++mind.melee.series >= profile.melee.retreat_every) {
            mind.melee.series       = 0;
            mind.melee.retreat_owed = true;
        }
    }
    return wish;
}

}  // namespace vw::game
