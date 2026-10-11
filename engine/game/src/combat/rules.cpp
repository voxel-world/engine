module vw.game;

import std;
import vw.core;
import vw.ecs;
import vw.world;

namespace vw::game {

auto health_of(const combat_rules& rules, float32 vitality) -> float32 {
    return rules.body_health + rules.health_per_vitality * (rules.body_vitality + vitality);
}

auto armor_reduction(const combat_rules& rules, float32 armor, uint32 attacker_tier) -> float32 {
    const float32 against = rules.armor_constant *
        std::pow(rules.tier_growth, static_cast<float32>(std::max(attacker_tier, 1U) - 1U));
    return armor > 0.0f ? armor / (armor + against) : 0.0f;
}

auto outgoing_damage(const combat_rules& rules, const attack_numbers& attack) -> float32 {
    return (attack.weapon_damage + attack.main_attribute) * attack.action_multiplier *
        attack.state_multiplier * attack.zone_multiplier * attack.spread *
        (attack.crit ? rules.crit_multiplier : 1.0f);
}

auto taken_damage(const combat_rules& rules, float32 outgoing, const defense_numbers& defense)
    -> float32 {
    return outgoing * (1.0f - defense.shield_share) *
        (1.0f - armor_reduction(rules, defense.armor, defense.attacker_tier));
}

auto whole_damage(float32 taken) -> int32 {
    return std::max(1, static_cast<int32>(std::lround(taken)));
}

auto zone_multiplier(const combat_rules& rules, body_zone zone) -> float32 {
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

auto combat_system::reseed(
    uint32 seed
) -> void {
    dice_.seed(seed);
}

auto combat_system::enlist(
    ecs::entity fighter, faction side, int32 health, const combat_stats_component& stats
) -> void {
    health_component vigor;
    vigor.health_     = std::max(health, 1);
    vigor.max_health_ = vigor.health_;
    world_->modify(fighter).with(faction_component{side}).with(std::move(vigor)).with(
        combat_stats_component{stats}
    );
}

auto combat_system::restore(
    ecs::entity fighter
) -> void {
    if (auto* vigor = world_->try_get<health_component>(fighter)) {
        vigor->health_ = vigor->max_health_;
    }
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
    };

    auto* vigor         = world_->try_get<health_component>(struck.target);
    const auto* attack  = world_->try_get<combat_stats_component>(struck.attacker);
    const auto* defense = world_->try_get<combat_stats_component>(struck.target);
    if (vigor == nullptr || attack == nullptr || defense == nullptr || vigor->is_spent() ||
        struck.zone == body_zone::shield) {
        return outcome;
    }

    const auto* own_side   = world_->try_get<faction_component>(struck.attacker);
    const auto* their_side = world_->try_get<faction_component>(struck.target);
    if (own_side != nullptr && their_side != nullptr &&
        own_side->get_faction() == their_side->get_faction()) {
        return outcome;
    }

    const auto* dodge = world_->try_get<dodge_component>(struck.target);
    if (dodge != nullptr && dodge->is_invulnerable()) {
        return outcome;
    }

    const auto roll = [&] {
        return static_cast<float32>(dice_() - std::mt19937::min()) /
            static_cast<float32>(std::mt19937::max() - std::mt19937::min());
    };
    const float32 spread = 1.0f + rules_.damage_spread * (2.0f * roll() - 1.0f);
    outcome.crit         = roll() < attack->crit_chance;

    const float32 outgoing = outgoing_damage(rules_, {
        .weapon_damage     = attack->weapon_damage,
        .main_attribute    = attack->main_attribute,
        .action_multiplier = struck.action_multiplier,
        .state_multiplier  = 1.0f,
        .zone_multiplier   =
            attack->aims_at_zones && struck.ranged ? zone_multiplier(rules_, struck.zone) : 1.0f,
        .spread            = spread,
        .crit              = outcome.crit,
    });
    const float32 taken = taken_damage(rules_, outgoing, {
        .armor         = defense->armor,
        .attacker_tier = attack->tier,
        .shield_share  = 0.0f,
    });

    outcome.damage  = whole_damage(taken);
    vigor->health_  = std::max(vigor->health_ - outcome.damage, 0);
    outcome.result  = blow_result::hurt;

    auto& reactions = world_->system<humanoid_reaction_system>();
    if (vigor->is_spent()) {
        const auto* own   = world_->try_get<ecs::transform_component>(struck.attacker);
        const auto* their = world_->try_get<ecs::transform_component>(struck.target);
        bool from_behind  = false;
        if (own != nullptr && their != nullptr) {
            const vec3f facing = turned(their->get_rotation(), {0.0f, 0.0f, 1.0f});
            const vec3f toward = own->get_position() - their->get_position();
            from_behind        = (facing.x * toward.x) + (facing.z * toward.z) < 0.0f;
        }
        static_cast<void>(
            reactions.die(struck.target, from_behind ? death_fall::forward : death_fall::backward)
        );
        outcome.result = blow_result::killed;
    } else if (std::to_underlying(struck.power) >= std::to_underlying(defense->steadiness)) {
        if (reactions.stagger(struck.target)) {
            outcome.result = blow_result::staggered;
        }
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

// см. docs/ENGINE.md#урон-и-здоровье
auto combat_system::update(float32) -> void {
    for (const auto& touch : world_->system<strike_system>().touches()) {
        static_cast<void>(land({
            .attacker          = touch.striker,
            .target            = touch.target,
            .zone              = touch.zone,
            .action_multiplier = touch.multiplier,
            .power             = touch.power,
            .point             = touch.point,
            .push              = touch.push,
        }));
    }

    for (const auto& hit : world_->system<projectile_system>().hits()) {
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
        }));
    }

    outcomes_.swap(landed_);
    landed_.clear();
}

}  // namespace vw::game
