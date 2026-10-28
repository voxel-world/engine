export module vw.game:moves.sword;

import std;

import vw.core;
import vw.ecs;
import vw.world;
import :combat.strike;
import :combat.resource;
import :moves.table;

// см. docs/ENGINE.md#заряженный-удар-и-способности-меча
export namespace vw::game {

class sword_moves_system;

enum class strike_kind : uint8 {
    none,
    light,
    overhead,
    heavy,
    whirl,
    pommel,
    telegraphed,
    telegraphed_heavy,
};

enum class whirl_phase : uint8 {
    none,
    gathering,
    spinning,
    braking,
};

struct sword_tuning final {
    float32 lunge_seconds           = 0.15f;
    float32 lunge_distance          = 20.0f;
    float32 finisher_lunge_distance = 40.0f;
    float32 chain_reset_seconds     = 0.3f;
    float32 attack_playback_rate    = 0.75f;
    float32 charge_decide_seconds   = 0.15f;
    float32 charge_full_seconds     = 0.5f;
    float32 charge_move_scale       = 1.0f;
    float32 charged_lunge_distance  = 25.0f;
    float32 whirl_turns             = 3.0f;
    float32 whirl_turn_seconds      = 0.3f;
    float32 whirl_gather_seconds    = 0.2f;
    float32 whirl_brake_seconds     = 0.25f;
    float32 whirl_move_scale        = 0.5f;
    float32 whirl_settle_seconds    = 0.06f;
    float32 pommel_lunge_distance   = 25.0f;
    std::array<float32, 3> chain_multipliers{1.0f, 1.0f, 1.5f};
    float32 overhead_multiplier     = 1.0f;
    float32 heavy_multiplier        = 2.0f;
    float32 whirl_multiplier        = 1.3f;
    float32 pommel_multiplier       = 0.5f;
    float32 pommel_stun_seconds     = 5.0f;
    float32 finisher_push           = 250.0f;
    float32 whirl_push              = 350.0f;
    float32 recoil_seconds          = 0.36f;
    float32 whirl_cost              = 30.0f;
    float32 whirl_cooldown_seconds  = 4.0f;
    float32 pommel_cost             = 20.0f;
    float32 pommel_cooldown_seconds = 5.0f;
    float32 telegraphed_heavy_multiplier = 1.7f;
    voxel warning_color             = voxels::amber[5];
};

struct sword_moves_component final {
    [[nodiscard]] auto is_swinging() const -> bool {
        return swinging_;
    }

    [[nodiscard]] auto is_hitting() const -> bool {
        return hit_window_;
    }

    [[nodiscard]] auto can_cancel() const -> bool {
        return cancel_open_;
    }

    [[nodiscard]] auto get_swing_count() const -> uint32 {
        return swing_count_;
    }

    [[nodiscard]] auto get_chain_step() const -> uint32 {
        return chain_step_;
    }

    [[nodiscard]] auto get_strike() const -> strike_kind {
        return strike_;
    }

    [[nodiscard]] auto is_heavy_strike() const -> bool {
        return strike_ == strike_kind::heavy;
    }

    [[nodiscard]] auto is_charging() const -> bool {
        return charging_;
    }

    [[nodiscard]] auto is_charge_ready() const -> bool {
        return charging_ && charge_ready_;
    }

    [[nodiscard]] auto get_charge_seconds() const -> float32 {
        return charge_seconds_;
    }

    [[nodiscard]] auto get_charge_count() const -> uint32 {
        return charge_count_;
    }

    [[nodiscard]] auto get_heavy_strike_count() const -> uint32 {
        return heavy_strike_count_;
    }

    [[nodiscard]] auto get_whirl_count() const -> uint32 {
        return whirl_count_;
    }

    [[nodiscard]] auto is_recoiling() const -> bool {
        return recoil_left_ > 0.0f;
    }

    [[nodiscard]] auto get_recoil_count() const -> uint32 {
        return recoil_count_;
    }

    [[nodiscard]] auto get_refused_count() const -> uint32 {
        return refused_count_;
    }

    [[nodiscard]] auto get_pommel_count() const -> uint32 {
        return pommel_count_;
    }

    [[nodiscard]] auto get_whirl_phase() const -> whirl_phase {
        return whirl_phase_;
    }

    [[nodiscard]] auto get_whirl_turn_degrees() const -> float32 {
        return math::degrees(whirl_turn_);
    }

    [[nodiscard]] auto get_attack_direction() const -> const vec3f& {
        return attack_facing_;
    }

    [[nodiscard]] auto get_moves() const -> const sword_table& {
        return moves_;
    }

    [[nodiscard]] auto is_warning() const -> bool {
        return warning_;
    }

private:
    friend class sword_moves_system;

    sword_table moves_;
    vec3f attack_facing_{0.0f, 0.0f, 0.0f};
    float32 heavy_buffered_      = -1.0f;
    float32 swing_seconds_       = 0.0f;
    float32 lunge_seconds_       = 0.0f;
    float32 attack_buffered_     = -1.0f;
    float32 whirl_buffered_      = -1.0f;
    float32 pommel_buffered_     = -1.0f;
    float32 since_swing_seconds_ = 0.0f;
    float32 charge_seconds_      = 0.0f;
    float32 whirl_spin_elapsed_  = -1.0f;
    float32 whirl_turn_          = 0.0f;
    float32 recoil_left_         = 0.0f;
    uint32 swing_count_          = 0;
    uint32 chain_step_           = 0;
    uint32 charge_count_         = 0;
    uint32 heavy_strike_count_   = 0;
    uint32 whirl_count_          = 0;
    uint32 pommel_count_         = 0;
    uint32 recoil_count_         = 0;
    uint32 refused_count_        = 0;
    strike_kind strike_          = strike_kind::none;
    whirl_phase whirl_phase_     = whirl_phase::none;
    bool charge_watch_           = false;
    bool charging_               = false;
    bool charge_ready_           = false;
    bool charge_heard_           = false;
    bool charge_frozen_          = false;
    bool swinging_               = false;
    bool swing_started_          = false;
    bool lunging_                = false;
    bool lunged_                 = false;
    bool hit_window_             = false;
    bool cancel_open_            = false;
    bool hit_opened_             = false;
    bool warning_                = false;
};

class sword_moves_system final {
public:
    static constexpr std::string_view system_name = "sword_moves";

    explicit sword_moves_system(ecs::world& w);

    auto update(float32 delta_time) -> void;

    auto grant(ecs::entity fighter, const sword_table& moves = {}) -> void;
    auto revoke(ecs::entity fighter) -> void;
    [[nodiscard]] auto as_move_set() -> move_set;

    [[nodiscard]] auto tuning() -> sword_tuning& {
        return tuning_;
    }

    [[nodiscard]] auto tuning() const -> const sword_tuning& {
        return tuning_;
    }

private:
    static auto read_events_(
        sword_moves_component& state, const ecs::animation_player_component& layers
    ) -> void;
    static auto end_swing_(sword_moves_component& state) -> void;
    static auto drop_charge_(sword_moves_component& state) -> void;
    auto spin_whirl_(sword_moves_component& state, float32 delta_time) const -> void;
    [[nodiscard]] auto weight_of_(const sword_moves_component& state) const -> strike_weight;

    struct warned_blade {
        ecs::entity blade;
        bool lit = false;
    };

    ecs::world* world_;
    sword_tuning tuning_;
    std::vector<warned_blade> warnings_;
    ecs::tick_event_cursor blow_cursor_;
};

}  // namespace vw::game
