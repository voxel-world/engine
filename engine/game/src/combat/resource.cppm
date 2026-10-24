export module vw.game:combat.resource;

import std;

import vw.core;
import vw.ecs;
import vw.world;
import :combat.rules;

// см. docs/ENGINE.md#ресурс-и-откаты
export namespace vw::game {

class resource_system;

enum class resource_kind : uint8 {
    none,
    rage,
    energy,
};

enum class ability_slot : uint8 {
    first,
    second,
    third,
    class_ability,
};

inline constexpr std::size_t ability_slot_count = 4;

struct resource_rules final {
    float32 rage_max              = 100.0f;
    float32 rage_per_hit          = 10.0f;
    float32 rage_per_block        = 10.0f;
    float32 rage_per_parry        = 20.0f;
    float32 rage_per_wound        = 10.0f;
    float32 rage_idle_seconds     = 8.0f;
    float32 rage_leak_per_second  = 3.0f;
    float32 energy_max            = 100.0f;
    float32 energy_per_second     = 4.0f;
    float32 energy_per_arrow      = 8.0f;
    float32 energy_per_far_arrow  = 15.0f;
    float32 energy_far_distance   = 300.0f;
    float32 energy_stall_seconds  = 2.0f;
};

struct resource_component final {
    [[nodiscard]] auto get_kind() const -> resource_kind {
        return kind_;
    }

    [[nodiscard]] auto get_value() const -> float32 {
        return value_;
    }

    [[nodiscard]] auto get_max() const -> float32 {
        return max_;
    }

    [[nodiscard]] auto is_stalled() const -> bool {
        return stall_left_ > 0.0f;
    }

private:
    friend class resource_system;

    resource_kind kind_    = resource_kind::none;
    float32 value_         = 0.0f;
    float32 max_           = 0.0f;
    float32 quiet_seconds_ = 0.0f;
    float32 stall_left_    = 0.0f;
};

struct cooldown_component final {
    [[nodiscard]] auto get_seconds_left(ability_slot slot) const -> float32 {
        return left_[std::to_underlying(slot)];
    }

    [[nodiscard]] auto get_seconds_full(ability_slot slot) const -> float32 {
        return full_[std::to_underlying(slot)];
    }

    [[nodiscard]] auto is_ready(ability_slot slot) const -> bool {
        return left_[std::to_underlying(slot)] <= 0.0f;
    }

private:
    friend class resource_system;

    std::array<float32, ability_slot_count> left_{};
    std::array<float32, ability_slot_count> full_{};
};

class resource_system final {
public:
    static constexpr std::string_view system_name = "resource";

    explicit resource_system(ecs::world& w);

    auto update(float32 delta_time) -> void;

    auto grant(ecs::entity fighter, resource_kind kind) -> void;
    auto revoke(ecs::entity fighter) -> void;
    auto give(ecs::entity fighter, float32 amount) -> void;

    [[nodiscard]] auto can_pay(ecs::entity fighter, ability_slot slot, float32 cost) const -> bool;
    auto pay(ecs::entity fighter, ability_slot slot, float32 cost, float32 cooldown_seconds) -> bool;

    [[nodiscard]] auto rules() -> resource_rules& {
        return rules_;
    }

private:
    auto gain_(ecs::entity fighter, resource_kind kind, float32 amount) -> void;

    ecs::world* world_;
    resource_rules rules_;
    ecs::tick_event_cursor blow_cursor_;
};

}  // namespace vw::game
