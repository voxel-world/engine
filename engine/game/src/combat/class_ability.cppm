export module vw.game:combat.class_ability;

import std;

import vw.core;
import vw.ecs;
import vw.world;
import :effects;
import :abilities;
import :combat.rules;
import :combat.resource;
import :classes;

// см. docs/architecture/game-combat.md#игра-и-бой
export namespace vw::game {

struct class_ability_rules final {
    float32 fury_damage_multiplier = 1.3f;
};

class class_ability_system final {
public:
    static constexpr std::string_view system_name = "class_ability";

    explicit class_ability_system(ecs::world& w);

    auto update(float32 delta_time) -> void;

    [[nodiscard]] auto ability_of(ecs::entity fighter) const -> std::optional<class_ability>;
    auto use_class_ability(ecs::entity fighter) -> bool;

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
