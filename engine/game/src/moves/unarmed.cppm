export module vw.game:moves.unarmed;

import std;

import vw.core;
import vw.ecs;
import vw.world;
import :combat.strike;
import :moves.table;
import :moves.common;

// см. docs/architecture/game-combat.md#игра-и-бой
export namespace vw::game {

class unarmed_moves_system;

inline constexpr std::string_view fist_box_name = "fist";

struct unarmed_tuning final {
    float32 chain_reset_seconds = 0.3f;
    float32 recoil_seconds      = 0.3f;
    float32 multiplier          = 1.0f;
};

struct unarmed_moves_component final {
    using written_by = unarmed_moves_system;

    [[nodiscard]] auto is_swinging() const -> bool {
        return swing.swinging;
    }

    [[nodiscard]] auto is_hitting() const -> bool {
        return swing.hit_window;
    }

    [[nodiscard]] auto can_cancel() const -> bool {
        return swing.cancel_open;
    }

    [[nodiscard]] auto is_recoiling() const -> bool {
        return recoil_left > 0.0f;
    }

    swing_track swing;

    vec3f attack_facing{0.0f, 0.0f, 0.0f};
    press_buffer attack_buffered;
    float32 since_swing_seconds = 0.0f;
    float32 recoil_left         = 0.0f;
    uint32 swing_count          = 0;
    uint32 chain_step           = 0;
    uint32 recoil_count         = 0;
};

class unarmed_moves_system final {
public:
    static constexpr std::string_view system_name = "unarmed_moves";

    explicit unarmed_moves_system(ecs::world& w);

    auto update(float32 delta_time) -> void;

    auto grant(ecs::entity fighter) -> void;
    auto revoke(ecs::entity fighter) -> void;
    [[nodiscard]] auto as_move_set() -> move_set;

    [[nodiscard]] auto tuning() -> unarmed_tuning& {
        return tuning_;
    }

private:
    ecs::world* world_;
    unarmed_tuning tuning_;
    ecs::tick_event_cursor blow_cursor_;
};

}  // namespace vw::game
