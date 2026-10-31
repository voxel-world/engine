export module vw.game:moves.sword;

import std;

import vw.core;
import vw.ecs;
import vw.world;
import :combat.strike;
import :combat.resource;
import :moves.table;
import :moves.common;

// см. docs/architecture/game-controls.md#ввод-движение-и-камера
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
    using written_by = sword_moves_system;

    [[nodiscard]] auto is_swinging() const -> bool {
        return swing.swinging;
    }

    [[nodiscard]] auto is_hitting() const -> bool {
        return swing.hit_window;
    }

    [[nodiscard]] auto can_cancel() const -> bool {
        return swing.cancel_open;
    }

    [[nodiscard]] auto is_heavy_strike() const -> bool {
        return strike == strike_kind::heavy;
    }

    [[nodiscard]] auto is_charge_ready() const -> bool {
        return charging && charge_ready;
    }

    [[nodiscard]] auto is_recoiling() const -> bool {
        return recoil_left > 0.0f;
    }

    [[nodiscard]] auto get_whirl_turn_degrees() const -> float32 {
        return math::degrees(whirl_turn);
    }

    swing_track swing;

    sword_table moves;
    vec3f attack_facing{0.0f, 0.0f, 0.0f};
    press_buffer heavy_buffered;
    float32 lunge_seconds       = 0.0f;
    press_buffer attack_buffered;
    press_buffer whirl_buffered;
    press_buffer pommel_buffered;
    float32 since_swing_seconds = 0.0f;
    float32 charge_seconds      = 0.0f;
    float32 whirl_spin_elapsed  = -1.0f;
    float32 whirl_turn          = 0.0f;
    float32 recoil_left         = 0.0f;
    uint32 swing_count          = 0;
    uint32 chain_step           = 0;
    uint32 charge_count         = 0;
    uint32 heavy_strike_count   = 0;
    uint32 whirl_count          = 0;
    uint32 pommel_count         = 0;
    uint32 recoil_count         = 0;
    uint32 refused_count        = 0;
    strike_kind strike          = strike_kind::none;
    whirl_phase whirl_phase     = whirl_phase::none;
    bool charge_watch           = false;
    bool charging               = false;
    bool charge_ready           = false;
    bool charge_heard           = false;
    bool charge_frozen          = false;
    bool lunging                = false;
    bool lunged                 = false;
    bool hit_opened             = false;
    bool warning                = false;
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
        sword_moves_component& state, const ecs::animation_events_component& events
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
