export module vw.game:combat.effects;

import std;

import vw.core;
import vw.ecs;
import vw.world;
import :combat.rules;
import :combat.resource;

// см. docs/ENGINE.md#временные-эффекты
export namespace vw::game {

class effects_system;

enum class effect_kind : uint8 {
    fury,
    focus,
};

inline constexpr std::size_t effect_kind_count = 2;

struct effect_rules final {
    float32 fury_cost              = 50.0f;
    float32 fury_seconds           = 8.0f;
    float32 fury_cooldown_seconds  = 30.0f;
    float32 fury_damage_multiplier = 1.3f;
    float32 focus_cost             = 50.0f;
    float32 focus_seconds          = 6.0f;
    float32 focus_cooldown_seconds = 30.0f;
};

struct effects_component final {
    [[nodiscard]] auto is_active(effect_kind kind) const -> bool {
        return left_[std::to_underlying(kind)] > 0.0f;
    }

    [[nodiscard]] auto get_seconds_left(effect_kind kind) const -> float32 {
        return left_[std::to_underlying(kind)];
    }

    [[nodiscard]] auto get_seconds_full(effect_kind kind) const -> float32 {
        return full_[std::to_underlying(kind)];
    }

private:
    friend class effects_system;

    std::array<float32, effect_kind_count> left_{};
    std::array<float32, effect_kind_count> full_{};
};

struct class_ability final {
    effect_kind effect       = effect_kind::fury;
    float32 cost             = 0.0f;
    float32 seconds          = 0.0f;
    float32 cooldown_seconds = 0.0f;
};

class effects_system final {
public:
    static constexpr std::string_view system_name = "effects";

    explicit effects_system(ecs::world& w);

    auto update(float32 delta_time) -> void;

    auto grant(ecs::entity fighter) -> void;
    auto start(ecs::entity fighter, effect_kind kind, float32 seconds) -> void;
    auto stop(ecs::entity fighter) -> void;

    [[nodiscard]] auto ability_of(ecs::entity fighter) const -> std::optional<class_ability>;
    auto use_class_ability(ecs::entity fighter) -> bool;
    [[nodiscard]] auto cooldown_of(effect_kind kind) const -> float32;

    [[nodiscard]] auto is_active(ecs::entity fighter, effect_kind kind) const -> bool;
    [[nodiscard]] auto damage_multiplier(ecs::entity attacker) const -> float32;
    [[nodiscard]] auto steadiness_of(ecs::entity target, poise own) const -> poise;

    [[nodiscard]] auto rules() -> effect_rules& {
        return rules_;
    }

    [[nodiscard]] auto rules() const -> const effect_rules& {
        return rules_;
    }

private:
    ecs::world* world_;
    effect_rules rules_;
};

}  // namespace vw::game
