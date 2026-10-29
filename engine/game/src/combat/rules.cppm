export module vw.game:combat.rules;

import std;

import vw.core;
import vw.ecs;
import vw.world;
import :combat.strike;
import :dice;

// см. docs/ENGINE.md#урон-и-здоровье
export namespace vw::game {

class combat_system;

struct combat_rules final {
    float32 armor_constant      = 60.0f;
    float32 tier_growth         = 1.6f;
    float32 damage_spread       = 0.05f;
    float32 crit_multiplier     = 2.0f;
    float32 head_multiplier     = 1.5f;
    float32 limb_multiplier     = 0.75f;
    float32 unarmed_damage      = 5.0f;
    float32 guard_cone_degrees        = 120.0f;
    float32 heavy_guard_cost          = 2.0f;
    float32 guard_regen_per_second    = 15.0f;
    float32 guard_rearm_share         = 0.5f;
    float32 guard_break_stun_seconds  = 1.0f;
    float32 parry_window_seconds      = 0.2f;
    float32 parry_rearm_seconds       = 0.5f;
    float32 parry_stun_seconds        = 0.8f;
};

// см. docs/ENGINE.md#числа-из-вещей
struct character_rules final {
    float32 base_health         = 20.0f;
    float32 health_per_vitality = 10.0f;
    float32 body_vitality       = 4.0f;
    float32 base_crit           = 0.05f;
    float32 crit_cap            = 0.35f;
    float32 carry_capacity      = 40.0f;
    float32 loaded_from         = 0.5f;
    float32 loaded_pace         = 0.9f;
    float32 overloaded_pace     = 0.6f;
    float32 dash_weight         = 10.0f;
    uint32 bag_slots            = 8;

    [[nodiscard]] static auto parse(std::string_view text) -> std::expected<character_rules, std::string>;
    [[nodiscard]] static auto load(const std::filesystem::path& file)
        -> std::expected<character_rules, std::string>;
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
    float32 block_threshold = 0.0f;
};

[[nodiscard]] auto health_of(const character_rules& rules, float32 vitality) -> float32;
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

// см. docs/ENGINE.md#блок-и-парирование
struct guard_component final {
    [[nodiscard]] auto get_threshold() const -> float32 {
        return threshold_;
    }

    [[nodiscard]] auto get_durability() const -> float32 {
        return durability_;
    }

    [[nodiscard]] auto get_max_durability() const -> float32 {
        return max_durability_;
    }

    [[nodiscard]] auto is_raised() const -> bool {
        return raised_;
    }

    [[nodiscard]] auto is_broken() const -> bool {
        return broken_;
    }

    [[nodiscard]] auto can_parry(float32 window_seconds) const -> bool {
        return may_parry_ && raised_ && parry_armed_ && raised_seconds_ <= window_seconds;
    }

    [[nodiscard]] auto get_blocks() const -> uint32 {
        return blocks_;
    }

    [[nodiscard]] auto get_parries() const -> uint32 {
        return parries_;
    }

    [[nodiscard]] auto get_breaks() const -> uint32 {
        return breaks_;
    }

private:
    friend class combat_system;

    float32 threshold_       = 0.0f;
    float32 durability_      = 0.0f;
    float32 max_durability_  = 0.0f;
    float32 raised_seconds_  = 0.0f;
    float32 lowered_seconds_ = std::numeric_limits<float32>::max();
    uint32 blocks_           = 0;
    uint32 parries_          = 0;
    uint32 breaks_           = 0;
    bool raised_             = false;
    bool broken_             = false;
    bool parry_armed_        = false;
    bool may_parry_          = true;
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
    bool recoils = false;
    bool unarmed = false;
    float32 root_seconds = 0.0f;
    float32 stun_seconds = 0.0f;
    strike_manner manner = strike_manner::slash;
    vec3f travel{0.0f, 0.0f, 0.0f};
};

enum class blow_result : uint8 {
    ignored,
    hurt,
    staggered,
    killed,
    blocked,
    parried,
    guard_broken,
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
    bool recoils = false;
    strike_manner manner = strike_manner::slash;
    vec3f travel{0.0f, 0.0f, 0.0f};
};

struct tick_death final {
    ecs::entity fighter;
    ecs::entity slayer;
    vec3f at{0.0f, 0.0f, 0.0f};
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
    auto resize(ecs::entity fighter, int32 health) -> void;
    auto heal(ecs::entity fighter, int32 amount) -> int32;

    auto shield(ecs::entity fighter, float32 threshold, float32 durability, bool parries = true) -> void;
    auto unshield(ecs::entity fighter) -> void;
    auto hold_guard(ecs::entity fighter, bool raised) -> bool;
    auto break_guard(ecs::entity fighter) -> bool;

    [[nodiscard]] auto rules() -> combat_rules& {
        return rules_;
    }

private:
    [[nodiscard]] auto settle_(const blow& struck) -> blow_outcome;
    [[nodiscard]] auto faces_(ecs::entity guarding, ecs::entity attacker) const -> bool;
    auto wear_guard_(guard_component& guard, float32 outgoing, strike_power power) const -> bool;
    [[nodiscard]] auto knocks_down_(const guard_component& guard, float32 outgoing, strike_power power) const
        -> bool;

    ecs::world* world_;
    combat_rules rules_;
    std::vector<blow_outcome> landed_;
    std::vector<ecs::entity> bounced_;
    ecs::tick_event_cursor touch_cursor_;
    ecs::tick_event_cursor hit_cursor_;
};

}  // namespace vw::game
