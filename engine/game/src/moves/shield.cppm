export module vw.game:moves.shield;

import std;

import vw.core;
import vw.ecs;
import vw.world;
import :combat.strike;
import :moves.table;
import :moves.common;

export namespace vw::game {

class shield_moves_system;

struct shield_tuning final {
    float32 charge_distance         = 180.0f;
    float32 charge_seconds          = 0.45f;
    float32 charge_multiplier       = 0.8f;
    float32 charge_push             = 200.0f;
    float32 charge_gain             = 30.0f;
    float32 charge_hit_gain         = 5.0f;
    float32 charge_cooldown_seconds = 10.0f;
};

struct shield_moves_component final {
    [[nodiscard]] auto is_guarding() const -> bool {
        return guarding_;
    }

    [[nodiscard]] auto is_charging() const -> bool {
        return charging_;
    }

    [[nodiscard]] auto get_charge_count() const -> uint32 {
        return charge_count_;
    }

    [[nodiscard]] auto get_blocked_hits() const -> uint32 {
        return blocked_hits_;
    }

    [[nodiscard]] auto get_guard_breaks() const -> uint32 {
        return guard_breaks_;
    }

    [[nodiscard]] auto get_moves() const -> const shield_table& {
        return moves_;
    }

private:
    friend class shield_moves_system;

    shield_table moves_;
    vec3f charge_facing_{0.0f, 0.0f, 1.0f};
    press_buffer charge_buffered_;
    float32 charge_elapsed_  = 0.0f;
    uint32 blocked_hits_     = 0;
    uint32 guard_breaks_     = 0;
    uint32 charge_count_     = 0;
    bool guarding_           = false;
    bool charging_           = false;
};

class shield_moves_system final {
public:
    static constexpr std::string_view system_name = "shield_moves";

    explicit shield_moves_system(ecs::world& w);

    auto update(float32 delta_time) -> void;

    auto grant(ecs::entity fighter, const shield_table& moves = {}) -> void;
    auto revoke(ecs::entity fighter) -> void;
    [[nodiscard]] auto as_move_set() -> move_set;

    auto break_guard(ecs::entity fighter) -> bool;

    [[nodiscard]] auto tuning() -> shield_tuning& {
        return tuning_;
    }

    [[nodiscard]] auto tuning() const -> const shield_tuning& {
        return tuning_;
    }

private:
    ecs::world* world_;
    shield_tuning tuning_;
    ecs::tick_event_cursor blow_cursor_;
};

}  // namespace vw::game
