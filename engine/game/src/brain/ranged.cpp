module vw.game;

import std;
import vw.core;
import vw.ecs;
import vw.world;
import vw.physics;

namespace vw::game {
// см. docs/architecture/game-ai.md#ии-и-арена
// см. docs/architecture/game-ai.md#ии-и-арена
auto brain_context::arc_aim(
    const seen_fighter& self, const seen_fighter& target, float32 lead_share
) const -> vec3f {
    constexpr float32 chest_height = 16.0f;
    const float32 speed            = std::max(world_->system<bow_moves_system>().tuning().bow_full_arrow_speed, 1.0f);
    const float32 pull             = std::abs(world_->system<ecs::physics_system>().get_gravity()) *
        world_->system<projectile_system>().tuning().gravity_scale;

    vec3f drift{0.0f, 0.0f, 0.0f};
    if (const auto* body = world_->try_get<ecs::rigid_body_component>(target.fighter)) {
        drift = vec3f{body->velocity.x, 0.0f, body->velocity.z} * lead_share;
    }
    vec3f met      = target.position;
    float32 flight = flat_distance(self.position, met) / speed;
    for (int32 pass = 0; pass < 2; ++pass) {
        met    = target.position + drift * flight;
        flight = flat_distance(self.position, met) / speed;
    }
    return met + vec3f{0.0f, chest_height + (0.5f * pull * flight * flight), 0.0f};
}

auto ranged_tactic::fire_line_(
    const brain_context& context, const vec3f& feet, const seen_fighter& target
) -> bool {
    constexpr float32 low_hand     = 13.0f;
    constexpr float32 high_hand    = 19.0f;
    constexpr float32 chest_height = 16.0f;
    const vec3f chest              = target.position + vec3f{0.0f, chest_height, 0.0f};
    return context.clear_between(feet + vec3f{0.0f, low_hand, 0.0f}, chest) &&
        context.clear_between(feet + vec3f{0.0f, high_hand, 0.0f}, chest);
}

auto ranged_tactic::fire_spot_near_(
    brain_context& context, ecs::entity ent, const seen_fighter& self, const seen_fighter& target,
    const brain_profile& profile, float32 least_range
) -> std::optional<vec3f> {
    constexpr std::array<float32, 4> steps{40.0f, 80.0f, 130.0f, 190.0f};
    constexpr int32 directions = 8;
    const auto* grid = context.world().system<ecs::world_grid_system>().grid();
    if (grid == nullptr) {
        return std::nullopt;
    }
    const walker_shape walker = context.walker_of(ent);
    for (const float32 step : steps) {
        for (int32 turn = 0; turn < directions; ++turn) {
            const float32 angle = 2.0f * std::numbers::pi_v<float32> * static_cast<float32>(turn) /
                static_cast<float32>(directions);
            const vec3f wanted = self.position + vec3f{std::sin(angle), 0.0f, std::cos(angle)} * step;
            const auto spot    = context.paths().stand_near(*grid, walker, wanted);
            if (!spot) {
                continue;
            }
            const float32 away = brain_context::flat_distance(*spot, target.position);
            if (away < least_range || away > profile.ranged.keep_max_range) {
                continue;
            }
            if (fire_line_(context, *spot, target)) {
                return spot;
            }
        }
    }
    return std::nullopt;
}

// см. docs/architecture/game-ai.md#ии-и-арена
auto ranged_tactic::refill_(
    brain_context& context, ecs::entity ent
) -> void {
    auto& world       = context.world();
    const auto& items = world.resource<item_catalog>();
    const auto arrows = items.arrow_kind();
    const auto left   = world.system<bow_moves_system>().arrows_left(ent);
    if (!arrows || !left || *left > 0 || world.get<body_status_component>(ent).dead) {
        return;
    }
    item quiver  = items.plain(*arrows);
    quiver.count = std::max(items.kind(*arrows).stack.bag, 1U);
    static_cast<void>(world.system<outfit_system>().give(ent, quiver));
}

// см. docs/architecture/game-ai.md#ии-и-арена
auto ranged_tactic::decide(
    brain_context& context, ecs::entity ent, brain_component& mind, float32 delta_time
) -> brain_wish {
    if (mind.profile.ranged.endless_arrows) {
        refill_(context, ent);
    }
    brain_wish wish;
    const auto* self   = context.place_of(ent);
    const auto* target = context.place_of(mind.sight.target);
    if (self == nullptr || target == nullptr) {
        mind.state          = brain_state::idle;
        mind.ranged.drawing = false;
        mind.ranged.loosing = false;
        return context.follow_leader(ent, mind, delta_time);
    }
    const auto& profile = mind.profile;

    if (!mind.sight.sees) {
        const float32 left  = brain_context::flat_distance(self->position, mind.sight.last_seen);
        mind.state          = brain_state::searching;
        mind.ranged.drawing = false;
        if (left > math::epsilon) {
            wish.face = mind.sight.last_seen - self->position;
        }
        if (left > profile.legs.arrive_range) {
            wish.go_to = mind.sight.last_seen;
        }
        return wish;
    }

    const float32 away = brain_context::flat_distance(self->position, target->position);
    if (away > math::epsilon) {
        wish.face = target->position - self->position;
    }
    mind.ranged.wait_left = std::max(mind.ranged.wait_left - delta_time, 0.0f);

    const auto* bow  = context.world().try_get<bow_moves_component>(ent);
    const auto phase = bow != nullptr ? bow->phase : bow_phase::rest;
    // см. docs/architecture/game-ai.md#ии-и-арена
    if (bow != nullptr && bow->ability != bow_ability::none) {
        wish.aim_at = context.arc_aim(*self, *target, profile.ranged.lead_share);
        mind.state = brain_state::shooting;
        return wish;
    }
    const bool backs_off = away < profile.ranged.backpedal_range;
    if (mind.ranged.loosing) {
        wish.back_off = backs_off;
        wish.aim_at = context.arc_aim(*self, *target, profile.ranged.lead_share);
        mind.state = brain_state::shooting;
        if (bow == nullptr || bow->arrows_loosed != mind.ranged.loosed_before || phase == bow_phase::rest) {
            mind.ranged.settle_left -= delta_time;
            mind.ranged.loosing = mind.ranged.settle_left > 0.0f;
        }
        return wish;
    }
    if (mind.ranged.drawing) {
        wish.aim_at           = context.arc_aim(*self, *target, profile.ranged.lead_share);
        wish.back_off         = backs_off;
        mind.state            = brain_state::shooting;
        mind.ranged.draw_wait = phase == bow_phase::rest ? mind.ranged.draw_wait + delta_time : 0.0f;
        if (bow == nullptr || mind.ranged.draw_wait > profile.ranged.cornered_seconds) {
            mind.ranged.drawing = false;
            return wish;
        }
        if (phase == bow_phase::holding) {
            mind.ranged.aim_left -= delta_time;
            if (mind.ranged.aim_left <= 0.0f) {
                mind.ranged.drawing       = false;
                mind.ranged.loosing       = true;
                mind.ranged.loosed_before = bow->arrows_loosed;
                mind.ranged.settle_left   = profile.ranged.follow_through_seconds;
                mind.ranged.wait_left     = profile.ranged.shot_pause_seconds;
                ++mind.ranged.shots;
                return wish;
            }
        }
        wish.draw = true;
        return wish;
    }

    // см. docs/architecture/game-ai.md#ии-и-арена
    mind.ranged.closing = away > profile.ranged.keep_max_range ||
        (mind.ranged.closing && away > profile.ranged.keep_max_range * (1.0f - profile.ranged.keep_slack_share));
    if (mind.ranged.closing) {
        mind.state                = brain_state::chasing;
        mind.ranged.has_fire_spot = false;
        wish.go_to                = target->position;
        return wish;
    }

    const bool clear_now = fire_line_(context, self->position, *target);
    if (clear_now == mind.ranged.line_clear) {
        mind.ranged.line_flip_seconds = 0.0f;
    } else {
        mind.ranged.line_flip_seconds += delta_time;
        if (mind.ranged.line_flip_seconds >= (clear_now ? profile.ranged.line_found_seconds : profile.ranged.line_lost_seconds)) {
            mind.ranged.line_clear        = clear_now;
            mind.ranged.line_flip_seconds = 0.0f;
        }
    }

    const bool pressed    = away < profile.ranged.keep_min_range;
    mind.ranged.hold_left = std::max(mind.ranged.hold_left - delta_time, 0.0f);
    mind.ranged.spot_wait -= delta_time;

    const bool can_draw = clear_now && mind.ranged.wait_left <= 0.0f && phase == bow_phase::rest &&
        bow != nullptr && !context.ally_in_the_way(*self, *target, profile.ally_lane_width);
    const auto begin_draw = [&] {
        // см. docs/architecture/game-ai.md#ии-и-арена
        if (!context.take_volley(mind.sight.target)) {
            return false;
        }
        mind.ranged.drawing   = true;
        mind.ranged.draw_wait = 0.0f;
        mind.ranged.aim_left  = profile.ranged.aim_seconds;
        wish.draw             = true;
        wish.opens_attack     = true;
        wish.aim_at           = context.arc_aim(*self, *target, profile.ranged.lead_share);
        return true;
    };
    // см. docs/architecture/game-ai.md#ии-и-арена
    if (backs_off && can_draw) {
        mind.state                = brain_state::retreating;
        mind.ranged.has_fire_spot = false;
        if (brain_context::looks_at(mind.look_yaw_degrees, self->position, target->position)) {
            wish.back_off = begin_draw();
        }
        return wish;
    }

    const bool walking = mind.ranged.has_fire_spot &&
        brain_context::flat_distance(self->position, mind.ranged.fire_spot) >= profile.legs.arrive_range &&
        mind.ranged.spot_wait > -profile.legs.lost_path_seconds;
    if (walking) {
        mind.state = mind.ranged.fleeing ? brain_state::retreating : brain_state::chasing;
        wish.go_to = mind.ranged.fire_spot;
        return wish;
    }
    mind.ranged.has_fire_spot = false;

    const bool wants_room = pressed && mind.ranged.hold_left <= 0.0f;
    if ((!mind.ranged.line_clear || wants_room) && mind.ranged.spot_wait <= 0.0f) {
        mind.ranged.spot_wait = profile.legs.path_seconds;
        const float32 roomy   = profile.ranged.keep_min_range * (1.0f + profile.ranged.keep_slack_share);
        auto spot             = fire_spot_near_(context, ent, *self, *target, profile, roomy);
        mind.ranged.fleeing   = spot.has_value() && pressed;
        if (!spot && !mind.ranged.line_clear) {
            spot = fire_spot_near_(context, ent, *self, *target, profile, 0.0f);
        }
        if (spot) {
            mind.ranged.has_fire_spot = true;
            mind.ranged.fire_spot     = *spot;
            mind.state                = mind.ranged.fleeing ? brain_state::retreating : brain_state::chasing;
            wish.go_to                = *spot;
            return wish;
        }
        if (mind.ranged.line_clear) {
            mind.ranged.hold_left = profile.ranged.hold_seconds;
        }
    }
    if (!mind.ranged.line_clear) {
        mind.state = brain_state::chasing;
        wish.go_to = target->position;
        return wish;
    }

    mind.state = brain_state::shooting;
    if (can_draw && brain_context::looks_at(mind.look_yaw_degrees, self->position, target->position)) {
        static_cast<void>(begin_draw());
    }
    return wish;
}

}  // namespace vw::game
