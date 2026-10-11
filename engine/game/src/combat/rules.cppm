export module vw.game:combat.rules;

import std;

import vw.core;
import vw.ecs;
import vw.world;
import :combat.strike;

// см. docs/ENGINE.md#урон-и-здоровье
export namespace vw::game {

class combat_system;

struct combat_rules final {
    float32 body_health         = 20.0f;
    float32 health_per_vitality = 10.0f;
    float32 body_vitality       = 4.0f;
    float32 armor_constant      = 60.0f;
    float32 tier_growth         = 1.6f;
    float32 damage_spread       = 0.05f;
    float32 crit_multiplier     = 2.0f;
    float32 head_multiplier     = 1.5f;
    float32 limb_multiplier     = 0.75f;
};

struct attack_numbers final {
    float32 weapon_damage     = 0.0f;
    float32 main_attribute    = 0.0f;
    float32 action_multiplier = 1.0f;
    float32 state_multiplier  = 1.0f;
    float32 zone_multiplier   = 1.0f;
    float32 spread            = 1.0f;
    bool crit                 = false;
};

struct defense_numbers final {
    float32 armor        = 0.0f;
    uint32 attacker_tier = 1;
    float32 shield_share = 0.0f;
};

[[nodiscard]] auto health_of(const combat_rules& rules, float32 vitality) -> float32;
[[nodiscard]] auto armor_reduction(const combat_rules& rules, float32 armor, uint32 attacker_tier)
    -> float32;
[[nodiscard]] auto outgoing_damage(const combat_rules& rules, const attack_numbers& attack)
    -> float32;
[[nodiscard]] auto taken_damage(
    const combat_rules& rules, float32 outgoing, const defense_numbers& defense
) -> float32;
[[nodiscard]] auto whole_damage(float32 taken) -> int32;
[[nodiscard]] auto zone_multiplier(const combat_rules& rules, body_zone zone) -> float32;

enum class faction : uint8 {
    players,
    undead,
};

enum class poise : uint8 {
    none,
    steady,
    unbreakable,
};

struct faction_component final {
    faction_component() = default;

    explicit faction_component(faction side) : side_{side} {}

    [[nodiscard]] auto get_faction() const -> faction {
        return side_;
    }

private:
    faction side_ = faction::players;
};

struct combat_stats_component final {
    float32 weapon_damage  = 0.0f;
    float32 main_attribute = 0.0f;
    float32 armor          = 0.0f;
    float32 crit_chance    = 0.0f;
    uint32 tier            = 1;
    poise steadiness       = poise::none;
    bool aims_at_zones     = false;
};

struct health_component final {
    [[nodiscard]] auto get_health() const -> int32 {
        return health_;
    }

    [[nodiscard]] auto get_max_health() const -> int32 {
        return max_health_;
    }

    [[nodiscard]] auto is_spent() const -> bool {
        return health_ <= 0;
    }

private:
    friend class combat_system;

    int32 health_     = 1;
    int32 max_health_ = 1;
};

struct blow final {
    ecs::entity attacker;
    ecs::entity target;
    body_zone zone           = body_zone::torso;
    float32 action_multiplier = 1.0f;
    strike_power power        = strike_power::light;
    vec3f point{0.0f, 0.0f, 0.0f};
    float32 push = 0.0f;
    bool ranged  = false;
};

enum class blow_result : uint8 {
    ignored,
    hurt,
    staggered,
    killed,
};

struct blow_outcome final {
    ecs::entity attacker;
    ecs::entity target;
    body_zone zone     = body_zone::none;
    int32 damage       = 0;
    bool crit          = false;
    blow_result result = blow_result::ignored;
    strike_power power = strike_power::light;
    vec3f point{0.0f, 0.0f, 0.0f};
    float32 push = 0.0f;
    bool ranged  = false;
};

class combat_system final {
public:
    static constexpr std::string_view system_name = "combat";

    explicit combat_system(ecs::world& w);

    auto update(float32 delta_time) -> void;

    auto enlist(ecs::entity fighter, faction side, int32 health, const combat_stats_component& stats)
        -> void;
    auto land(const blow& struck) -> blow_outcome;
    auto restore(ecs::entity fighter) -> void;
    auto reseed(uint32 seed) -> void;

    [[nodiscard]] auto outcomes() const -> std::span<const blow_outcome> {
        return outcomes_;
    }

    [[nodiscard]] auto rules() -> combat_rules& {
        return rules_;
    }

private:
    [[nodiscard]] auto settle_(const blow& struck) -> blow_outcome;

    ecs::world* world_;
    combat_rules rules_;
    std::mt19937 dice_{7};
    std::vector<blow_outcome> outcomes_;
    std::vector<blow_outcome> landed_;
};

}  // namespace vw::game
