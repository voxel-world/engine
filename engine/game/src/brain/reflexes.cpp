module vw.game;

import std;
import vw.core;
import vw.ecs;
import vw.world;
import vw.physics;

namespace vw::game {
namespace {

constexpr float32 skill_pause_seconds = 0.5f;

}  // namespace

// см. docs/architecture/game-ai.md#ии-и-арена
auto brain_context::choose_skill(
    ecs::entity ent, brain_component& mind, brain_wish& wish, float32 delta_time
) const -> void {
    mind.reflex.skill_wait      = std::max(mind.reflex.skill_wait - delta_time, 0.0f);
    mind.reflex.dodge_rest_left = std::max(mind.reflex.dodge_rest_left - delta_time, 0.0f);
    const auto& profile         = mind.profile;
    const auto* self            = place_of(ent);
    const auto* target          = place_of(mind.sight.target);
    if (profile.skills.empty() || mind.reflex.skill_wait > 0.0f || self == nullptr || target == nullptr ||
        !mind.sight.sees || world_->get<body_status_component>(ent).body_locked) {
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
        const bool dodges = skill.dodges;
        std::optional<ability_slot> slot;
        if (dodges) {
            const auto& stamina = world_->system<stamina_system>();
            if (dodge == nullptr || dodge->dodging || !stamina.can_pay(ent, stamina.tuning().segment) ||
                mind.reflex.dodge_rest_left > 0.0f) {
                continue;
            }
        } else {
            const ability_state& found = held[std::to_underlying(ability_def_of(skill.ability).slot)];
            if (found.id != skill.ability || !found.is_ready()) {
                continue;
            }
            slot = ability_def_of(skill.ability).slot;
        }

        const seen_fighter* about = target;
        bool holds                = false;
        switch (skill.cue) {
            case skill_cue::fighting:
                holds = mind.state == brain_state::striking ||
                    mind.state == brain_state::shooting || mind.state == brain_state::guarding;
                break;
            case skill_cue::target_within:
                holds = within(*target, skill.least_range, skill.most_range) &&
                    (grid == nullptr || paths_.walks_straight(
                                            *grid, walker_of(ent), self->position, target->position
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
                holds = guard != nullptr && guard->raised && away <= skill.most_range;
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
            // см. docs/architecture/game-ai.md#ии-и-арена
            case skill_cue::blow_coming:
            case skill_cue::heavy_coming: {
                const bool heavy_only = skill.cue == skill_cue::heavy_coming;
                enemies([&](const seen_fighter& other) {
                    if (holds) {
                        return;
                    }
                    const threat danger = threat_from(*self, other, profile);
                    const auto* tell    = world_->try_get<combat_tell_component>(other.fighter);
                    const bool warns    = tell != nullptr && tell->warning &&
                        flat_distance(self->position, other.position) <= profile.reflexes.threat_range;
                    const bool heavy   = danger.kind == threat_kind::charge || warns;
                    const bool loosing = danger.kind != threat_kind::shot ||
                        (tell != nullptr && tell->imminent);
                    if (!(heavy || (!heavy_only && danger.kind != threat_kind::none && loosing))) {
                        return;
                    }
                    const uint32 id = danger.id != 0 ? danger.id : tell->id;
                    if (share_of(id, ent.index) < profile.reflexes.dodge_share) {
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
            wish.strike           = false;
            wish.heavy            = false;
            wish.charge           = false;
            wish.draw             = false;
            mind.melee.charging   = false;
            mind.ranged.drawing   = false;
            mind.melee.combo_owed = false;
        }
        if (dodges) {
            wish.dodge_from             = about->position;
            mind.reflex.dodge_rest_left = profile.reflexes.dodge_rest_seconds;
        } else {
            wish.go_to.reset();
            wish.face = about->position - self->position;
            if (const auto* tactic = tactic_of(profile.behavior); tactic != nullptr && tactic->aims()) {
                wish.aim_at = arc_aim(*self, *about, profile.ranged.lead_share);
            }
            // см. docs/architecture/game-ai.md#ии-и-арена
            if (skill.cue != skill_cue::fighting &&
                !looks_at(mind.look_yaw_degrees, self->position, about->position)) {
                return;
            }
            wish.skill = action_of(*slot);
        }
        mind.reflex.skill_wait = skill_pause_seconds;
        ++mind.reflex.skills_used;
        return;
    }
}

}  // namespace vw::game
