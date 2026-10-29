export module vw.game:moves.unarmed;

import std;

import vw.core;
import vw.ecs;
import vw.world;
import :combat.strike;
import :moves.table;
import :moves.common;

// см. docs/ENGINE.md#без-оружия
export namespace vw::game {

class unarmed_moves_system;

inline constexpr std::string_view fist_box_name = "fist";

struct unarmed_tuning final {
    float32 chain_reset_seconds = 0.3f;
    float32 recoil_seconds      = 0.3f;
    float32 multiplier          = 1.0f;
};

struct unarmed_moves_component final {
    [[nodiscard]] auto is_swinging() const -> bool {
        return swing_.swinging;
    }

    [[nodiscard]] auto is_hitting() const -> bool {
        return swing_.hit_window;
    }

    [[nodiscard]] auto can_cancel() const -> bool {
        return swing_.cancel_open;
    }

    [[nodiscard]] auto is_recoiling() const -> bool {
        return recoil_left_ > 0.0f;
    }

    [[nodiscard]] auto get_swing_count() const -> uint32 {
        return swing_count_;
    }

    [[nodiscard]] auto get_chain_step() const -> uint32 {
        return chain_step_;
    }

    [[nodiscard]] auto get_recoil_count() const -> uint32 {
        return recoil_count_;
    }

    [[nodiscard]] auto get_attack_direction() const -> const vec3f& {
        return attack_facing_;
    }

private:
    friend class unarmed_moves_system;

    swing_track swing_;

    vec3f attack_facing_{0.0f, 0.0f, 0.0f};
    press_buffer attack_buffered_;
    float32 since_swing_seconds_ = 0.0f;
    float32 recoil_left_         = 0.0f;
    uint32 swing_count_          = 0;
    uint32 chain_step_           = 0;
    uint32 recoil_count_         = 0;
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
