module vw.game;

import std;
import vw.core;
import vw.world;

namespace vw::game {

auto health_of(
    const character_rules& rules, float32 vitality
) -> float32 {
    return rules.base_health + rules.health_per_vitality * vitality;
}

auto armor_reduction(
    const combat_rules& rules, float32 armor, uint32 attacker_tier
) -> float32 {
    const float32 against = rules.armor_constant *
        std::pow(rules.tier_growth, static_cast<float32>(std::max(attacker_tier, 1U) - 1U));
    return armor > 0.0f ? armor / (armor + against) : 0.0f;
}

auto outgoing_damage(
    const combat_rules& rules, const attack_numbers& attack
) -> float32 {
    return (attack.weapon_damage + attack.main_attribute) * attack.action_multiplier *
        attack.state_multiplier * attack.zone_multiplier * attack.spread *
        (attack.crit ? rules.crit_multiplier : 1.0f);
}

auto taken_damage(
    const combat_rules& rules, float32 outgoing, const defense_numbers& defense
) -> float32 {
    return std::max(outgoing - defense.block_threshold, 0.0f) *
        (1.0f - armor_reduction(rules, defense.armor, defense.attacker_tier));
}

auto whole_damage(
    float32 taken
) -> int32 {
    return std::max(1, static_cast<int32>(std::lround(taken)));
}

auto zone_multiplier(
    const combat_rules& rules, body_zone zone
) -> float32 {
    switch (zone) {
        case body_zone::head:
            return rules.head_multiplier;
        case body_zone::limb:
            return rules.limb_multiplier;
        case body_zone::none:
        case body_zone::torso:
        case body_zone::shield:
            break;
    }
    return 1.0f;
}

combat_system::combat_system(
    ecs::world& w
)
    : world_{&w} {}

auto combat_system::enlist(
    ecs::entity fighter, faction side, int32 health, const combat_stats_component& stats
) -> void {
    health_component vigor;
    vigor.health     = std::max(health, 1);
    vigor.max_health = vigor.health;
    world_->modify(fighter)
        .with(faction_component{side})
        .with(std::move(vigor))
        .with(combat_stats_component{stats});
}

auto combat_system::restore(
    ecs::entity fighter
) -> void {
    if (auto* vigor = world_->registry().try_get<health_component>(fighter)) {
        vigor->health = vigor->max_health;
    }
}

auto combat_system::heal(
    ecs::entity fighter, int32 amount
) -> int32 {
    auto* vigor = world_->registry().try_get<health_component>(fighter);
    if (vigor == nullptr || vigor->is_spent() || amount <= 0) {
        return 0;
    }
    const int32 healed = std::min(amount, vigor->max_health - vigor->health);
    vigor->health += healed;
    return healed;
}

auto combat_system::resize(
    ecs::entity fighter, int32 health
) -> void {
    if (auto* vigor = world_->registry().try_get<health_component>(fighter)) {
        const int32 wanted = std::max(health, 1);
        vigor->health =
            vigor->health == vigor->max_health ? wanted : std::min(vigor->health, wanted);
        vigor->max_health = wanted;
    }
}

auto combat_system::shield(
    ecs::entity fighter, float32 threshold, float32 durability, bool parries
) -> void {
    guard_component guard;
    guard.may_parry      = parries;
    guard.threshold      = std::max(threshold, 0.0f);
    guard.max_durability = std::max(durability, 1.0f);
    guard.durability     = guard.max_durability;
    world_->modify(fighter).with(std::move(guard));
}

auto combat_system::unshield(
    ecs::entity fighter
) -> void {
    if (world_->has<guard_component>(fighter)) {
        world_->modify(fighter).without<guard_component>();
    }
}

auto combat_system::hold_guard(
    ecs::entity fighter, bool raised
) -> bool {
    auto* guard = world_->registry().try_get<guard_component>(fighter);
    if (guard == nullptr) {
        return false;
    }
    const bool up = raised && !guard->broken;
    if (up && !guard->raised) {
        guard->raised_seconds = 0.0f;
        guard->parry_armed    = guard->lowered_seconds >= rules_.parry_rearm_seconds;
    } else if (!up && guard->raised) {
        guard->lowered_seconds = 0.0f;
    }
    guard->raised = up;
    return up;
}

auto combat_system::break_guard(
    ecs::entity fighter
) -> bool {
    auto* guard = world_->registry().try_get<guard_component>(fighter);
    if (guard == nullptr || !guard->raised) {
        return false;
    }
    if (!world_->system<humanoid_reaction_system>().stagger(
            fighter, rules_.guard_break_stun_seconds, stagger_kind::guard_break
        )) {
        return false;
    }
    guard->durability      = 0.0f;
    guard->broken          = true;
    guard->raised          = false;
    guard->lowered_seconds = 0.0f;
    ++guard->breaks;
    return true;
}

auto combat_system::faces_(
    ecs::entity guarding, ecs::entity attacker
) const -> bool {
    const auto* own   = world_->try_get<ecs::transform_component>(guarding);
    const auto* their = world_->try_get<ecs::transform_component>(attacker);
    if (own == nullptr || their == nullptr) {
        return false;
    }
    const vec3f facing = turned(own->get_rotation(), {0.0f, 0.0f, 1.0f});
    vec3f toward       = their->get_position() - own->get_position();
    toward.y           = 0.0f;
    const vec3f ahead{facing.x, 0.0f, facing.z};
    if (math::length(toward) <= math::epsilon || math::length(ahead) <= math::epsilon) {
        return true;
    }
    const float32 edge = std::cos(math::radians(rules_.guard_cone_degrees * 0.5f));
    return math::dot(math::normalize(ahead), math::normalize(toward)) >= edge;
}

auto combat_system::wear_guard_(
    guard_component& guard, float32 outgoing, strike_power power
) const -> bool {
    const bool heavy = std::to_underlying(power) >= std::to_underlying(strike_power::heavy);
    const float32 cost =
        std::min(outgoing, guard.threshold) * (heavy ? rules_.heavy_guard_cost : 1.0f);
    guard.durability = std::max(guard.durability - cost, 0.0f);
    ++guard.blocks;
    return guard.durability <= 0.0f;
}

auto combat_system::knocks_down_(
    const guard_component& guard, float32 outgoing, strike_power power
) const -> bool {
    const bool heavy = std::to_underlying(power) >= std::to_underlying(strike_power::heavy);
    return power == strike_power::crushing || (heavy && outgoing > guard.threshold);
}

auto combat_system::settle_(
    const blow& struck
) -> blow_outcome {
    blow_outcome outcome{
        .attacker = struck.attacker,
        .target   = struck.target,
        .zone     = struck.zone,
        .power    = struck.power,
        .point    = struck.point,
        .push     = struck.push,
        .ranged   = struck.ranged,
        .manner   = struck.manner,
        .travel   = struck.travel,
    };

    auto* vigor         = world_->registry().try_get<health_component>(struck.target);
    const auto* attack  = world_->try_get<combat_stats_component>(struck.attacker);
    const auto* defense = world_->try_get<combat_stats_component>(struck.target);
    if (vigor == nullptr || attack == nullptr || defense == nullptr || vigor->is_spent()) {
        return outcome;
    }

    const auto* own_side   = world_->try_get<faction_component>(struck.attacker);
    const auto* their_side = world_->try_get<faction_component>(struck.target);
    if (own_side != nullptr && their_side != nullptr &&
        own_side->get_faction() == their_side->get_faction()) {
        return outcome;
    }

    const auto* dodge = world_->try_get<dodge_component>(struck.target);
    if ((dodge != nullptr && dodge->invulnerable) ||
        world_->system<effects_system>().is_active(struck.target, effect_kind::untouchable)) {
        return outcome;
    }

    auto& dice           = world_->system<dice_system>().dice_for(dice_stream::combat);
    const float32 spread = 1.0f + rules_.damage_spread * (2.0f * dice.unit() - 1.0f);
    outcome.crit         = dice.unit() < attack->crit_chance;

    const auto& ability    = world_->system<class_ability_system>();
    const float32 outgoing = outgoing_damage(
        rules_,
        {
            .weapon_damage     = struck.unarmed ? rules_.unarmed_damage : attack->weapon_damage,
            .main_attribute    = attack->main_attribute,
            .action_multiplier = struck.action_multiplier,
            .state_multiplier  = ability.damage_multiplier(struck.attacker),
            .zone_multiplier   = attack->aims_at_zones && struck.ranged ?
                  zone_multiplier(rules_, struck.zone) :
                  1.0f,
            .spread            = spread,
            .crit              = outcome.crit,
        }
    );
    auto& reactions = world_->system<humanoid_reaction_system>();
    auto* guard     = world_->registry().try_get<guard_component>(struck.target);
    const bool up   = guard != nullptr && guard->raised;

    const auto give_way = [&] {
        guard->broken          = true;
        guard->raised          = false;
        guard->lowered_seconds = 0.0f;
        ++guard->breaks;
        static_cast<void>(reactions.stagger(
            struck.target, rules_.guard_break_stun_seconds, stagger_kind::guard_break
        ));
        outcome.result = blow_result::guard_broken;
    };
    const auto flinches = [&] { return outcome.damage > 0 && reactions.flinch(struck.target); };

    if (struck.zone == body_zone::shield) {
        if (!up) {
            return outcome;
        }
        outcome.result = blow_result::blocked;
        if (wear_guard_(*guard, outgoing, struck.power)) {
            give_way();
        }
        return outcome;
    }

    float32 block_threshold = 0.0f;
    bool blocked            = false;
    bool gave_way           = false;
    if (up && !struck.ranged && faces_(struck.target, struck.attacker)) {
        const bool knocked = knocks_down_(*guard, outgoing, struck.power);
        if (!knocked && guard->can_parry(rules_.parry_window_seconds)) {
            guard->parry_armed = false;
            ++guard->parries;
            static_cast<void>(
                reactions.stagger(struck.attacker, rules_.parry_stun_seconds, stagger_kind::parried)
            );
            outcome.result  = blow_result::parried;
            outcome.recoils = true;
            return outcome;
        }
        block_threshold = guard->threshold;
        blocked         = true;
        gave_way        = wear_guard_(*guard, outgoing, struck.power) || knocked;
        if (knocked) {
            guard->durability = 0.0f;
        }
        outcome.recoils = struck.recoils && !knocked;
    }

    const float32 taken = taken_damage(
        rules_,
        outgoing,
        {
            .armor           = defense->armor,
            .attacker_tier   = attack->tier,
            .block_threshold = block_threshold,
        }
    );

    outcome.damage = taken > 0.0f ? whole_damage(taken) : 0;
    if (struck.root_seconds > 0.0f && outcome.damage > 0) {
        world_->system<effects_system>().start(
            struck.target, effect_kind::rooted, struck.root_seconds, effect_source::hit
        );
    }
    vigor->health  = std::max(vigor->health - outcome.damage, 0);
    outcome.result = blocked ? blow_result::blocked : blow_result::hurt;

    if (vigor->is_spent()) {
        static_cast<void>(reactions.die(struck.target));
        outcome.result = blow_result::killed;
    } else if (gave_way) {
        give_way();
    } else if (blocked) {
        static_cast<void>(flinches());
    } else if (std::to_underlying(struck.power) >=
               std::to_underlying(ability.steadiness_of(struck.target, defense->steadiness))) {
        if (reactions.stagger(struck.target, struck.stun_seconds)) {
            outcome.result = blow_result::staggered;
        } else {
            static_cast<void>(flinches());
        }
    } else {
        static_cast<void>(flinches());
    }
    return outcome;
}

auto combat_system::land(
    const blow& struck
) -> blow_outcome {
    const auto outcome = settle_(struck);
    if (outcome.result != blow_result::ignored) {
        landed_.push_back(outcome);
    }
    return outcome;
}

auto combat_system::update(
    float32 delta_time
) -> void {
    bounced_.clear();
    for (const auto& touch : world_->tick_events<strike_touch>(touch_cursor_)) {
        if (std::ranges::find(bounced_, touch.weapon) != bounced_.end()) {
            continue;
        }
        const auto outcome = land({
            .attacker          = touch.striker,
            .target            = touch.target,
            .zone              = touch.zone,
            .action_multiplier = touch.multiplier,
            .power             = touch.power,
            .point             = touch.point,
            .push              = touch.push,
            .recoils           = touch.recoils,
            .unarmed           = touch.unarmed,
            .stun_seconds      = touch.stun_seconds,
            .manner            = touch.manner,
            .travel            = touch.travel,
        });
        if (outcome.recoils) {
            bounced_.push_back(touch.weapon);
        }
    }

    for (const auto& hit : world_->tick_events<projectile_hit>(hit_cursor_)) {
        if (!hit.target.is_valid() || hit.zone == body_zone::none) {
            continue;
        }
        static_cast<void>(land({
            .attacker          = hit.owner,
            .target            = hit.target,
            .zone              = hit.zone,
            .action_multiplier = hit.multiplier,
            .power             = hit.power,
            .point             = hit.point,
            .ranged            = true,
            .root_seconds      = hit.root_seconds,
            .stun_seconds      = hit.stun_seconds,
            .manner            = strike_manner::thrust,
            .travel            = hit.velocity,
        }));
    }

    for (const blow_outcome& outcome : landed_) {
        world_->post_tick_event(outcome);
        if (outcome.result == blow_result::killed) {
            const auto* placed = world_->try_get<ecs::transform_component>(outcome.target);
            world_->post_tick_event(
                tick_death{
                    .fighter = outcome.target,
                    .slayer  = outcome.attacker,
                    .at      = placed != nullptr ? placed->get_position() : outcome.point,
                }
            );
        }
    }
    landed_.clear();

    world_->registry().for_each<guard_component>([&](ecs::entity, guard_component& guard) {
        if (guard.raised) {
            guard.raised_seconds += delta_time;
            return;
        }
        if (guard.lowered_seconds < std::numeric_limits<float32>::max()) {
            guard.lowered_seconds += delta_time;
        }
        guard.durability = std::min(
            guard.durability + rules_.guard_regen_per_second * delta_time, guard.max_durability
        );
        if (guard.broken && guard.durability >= guard.max_durability * rules_.guard_rearm_share) {
            guard.broken = false;
        }
    });
}

}  // namespace vw::game
