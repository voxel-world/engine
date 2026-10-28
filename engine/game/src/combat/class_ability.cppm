export module vw.game:combat.class_ability;

import std;

import vw.core;
import vw.ecs;
import vw.world;
import :effects;
import :abilities;
import :combat.rules;
import :combat.resource;

// см. docs/ENGINE.md#временные-эффекты
export namespace vw::game {

struct class_ability_rules final {
    float32 fury_cost              = 50.0f;
    float32 fury_seconds           = 8.0f;
    float32 fury_cooldown_seconds  = 30.0f;
    float32 fury_damage_multiplier = 1.3f;
    float32 focus_cost             = 50.0f;
    float32 focus_seconds          = 6.0f;
    float32 focus_cooldown_seconds = 30.0f;
};

struct class_ability final {
    ability_id id            = ability_id::fury;
    effect_kind effect       = effect_kind::fury;
    float32 cost             = 0.0f;
    float32 seconds          = 0.0f;
    float32 cooldown_seconds = 0.0f;
};

class class_ability_system final {
public:
    static constexpr std::string_view system_name = "class_ability";

    explicit class_ability_system(ecs::world& w);

    auto update(float32 delta_time) -> void;

    [[nodiscard]] auto ability_of(ecs::entity fighter) const -> std::optional<class_ability>;
    auto use_class_ability(ecs::entity fighter) -> bool;
    [[nodiscard]] auto cooldown_of(effect_kind kind) const -> float32;

    [[nodiscard]] auto damage_multiplier(ecs::entity attacker) const -> float32;
    [[nodiscard]] auto steadiness_of(ecs::entity target, poise own) const -> poise;

    [[nodiscard]] auto rules() -> class_ability_rules& {
        return rules_;
    }

    [[nodiscard]] auto rules() const -> const class_ability_rules& {
        return rules_;
    }

private:
    ecs::world* world_;
    class_ability_rules rules_;
};

}  // namespace vw::game
