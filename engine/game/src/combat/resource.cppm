export module vw.game:combat.resource;

import std;

import vw.core;
import vw.ecs;
import vw.world;
import :combat.rules;

// см. docs/architecture/game-combat.md#игра-и-бой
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
    using written_by = resource_system;

    [[nodiscard]] auto is_stalled() const -> bool {
        return stall_left > 0.0f;
    }

    resource_kind kind    = resource_kind::none;
    float32 value         = 0.0f;
    float32 max           = 0.0f;
    float32 quiet_seconds = 0.0f;
    float32 stall_left    = 0.0f;
};

struct cooldown_component final {
    using written_by = resource_system;

    [[nodiscard]] auto get_seconds_left(ability_slot slot) const -> float32 {
        return left[std::to_underlying(slot)];
    }

    [[nodiscard]] auto get_seconds_full(ability_slot slot) const -> float32 {
        return full[std::to_underlying(slot)];
    }

    [[nodiscard]] auto is_ready(ability_slot slot) const -> bool {
        return left[std::to_underlying(slot)] <= 0.0f;
    }

    std::array<float32, ability_slot_count> left{};
    std::array<float32, ability_slot_count> full{};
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
