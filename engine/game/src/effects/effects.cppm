export module vw.game:effects;

import std;

import vw.core;
import vw.ecs;
import vw.world;

// см. docs/ENGINE.md#временные-эффекты
export namespace vw::game {

class effects_system;

enum class effect_kind : uint8 {
    fury,
    focus,
    stun,
    guard_broken,
    parried,
};

inline constexpr std::size_t effect_kind_count = 5;

enum class effect_source : uint8 {
    ability,
    item,
    hit,
    potion,
};

enum class effect_stack : uint8 {
    refresh,
    strongest,
    add,
    diminish,
};

[[nodiscard]] auto stack_of(effect_kind kind) -> effect_stack;
[[nodiscard]] auto holds_still(effect_kind kind) -> bool;

struct effects_rules final {
    float32 stun_memory_seconds = 15.0f;
    std::array<float32, 4> stun_shares{1.0f, 0.5f, 0.25f, 0.0f};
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

    [[nodiscard]] auto get_source(effect_kind kind) const -> effect_source {
        return source_[std::to_underlying(kind)];
    }

    [[nodiscard]] auto has_ended(effect_kind kind) const -> bool {
        return ended_[std::to_underlying(kind)];
    }

    [[nodiscard]] auto is_held_still() const -> bool;
    [[nodiscard]] auto has_let_go() const -> bool;

    [[nodiscard]] auto get_stun_tier() const -> uint32 {
        return stun_tier_;
    }

private:
    friend class effects_system;

    std::array<float32, effect_kind_count> left_{};
    std::array<float32, effect_kind_count> full_{};
    std::array<effect_source, effect_kind_count> source_{};
    std::array<bool, effect_kind_count> ended_{};
    float32 stun_memory_left_ = 0.0f;
    uint32 stun_tier_         = 0;
};

class effects_system final {
public:
    static constexpr std::string_view system_name = "effects";

    explicit effects_system(ecs::world& w);

    auto update(float32 delta_time) -> void;

    auto grant(ecs::entity fighter) -> void;
    auto start(ecs::entity fighter, effect_kind kind, float32 seconds, effect_source source)
        -> void;
    auto stop(ecs::entity fighter) -> void;

    [[nodiscard]] auto is_active(ecs::entity fighter, effect_kind kind) const -> bool;
    [[nodiscard]] auto is_held_still(ecs::entity fighter) const -> bool;

    [[nodiscard]] auto rules() -> effects_rules& {
        return rules_;
    }

    [[nodiscard]] auto rules() const -> const effects_rules& {
        return rules_;
    }

private:
    ecs::world* world_;
    effects_rules rules_;
};

}  // namespace vw::game
