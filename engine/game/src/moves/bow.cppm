export module vw.game:moves.bow;

import std;

import vw.core;
import vw.asset;
import vw.ecs;
import vw.world;
import :input.mapper;
import :control;
import :combat.strike;
import :combat.resource;
import :moves.table;
import :moves.common;

// см. docs/ENGINE.md#лук
export namespace vw::game {

class bow_moves_system;

enum class bow_phase : uint8 {
    rest,
    drawing,
    holding,
    releasing,
};

enum class bow_ability : uint8 {
    none,
    volley,
    pin,
    backstep,
};

struct bow_tuning final {
    float32 bow_draw_playback_rate       = 1.0f;
    float32 bow_full_draw_seconds        = 0.8f;
    float32 bow_quick_draw_seconds       = 0.25f;
    float32 bow_quick_arrow_speed        = 220.0f;
    float32 bow_full_arrow_speed         = 900.0f;
    float32 bow_aim_reach                = 4000.0f;
    float32 bow_release_fallback_seconds = 0.08f;
    float32 bow_quick_multiplier         = 0.6f;
    float32 bow_full_multiplier          = 2.2f;
    float32 ability_windup_seconds       = 0.15f;
    float32 ability_seconds              = 0.45f;
    uint32 volley_arrows                 = 5;
    float32 volley_cone_degrees          = 40.0f;
    float32 volley_multiplier            = 0.6f;
    float32 volley_cost                  = 45.0f;
    float32 volley_cooldown_seconds      = 4.0f;
    float32 pin_windup_seconds           = 0.3f;
    float32 pin_multiplier               = 1.5f;
    float32 pin_stun_seconds             = 5.0f;
    float32 pin_cost                     = 35.0f;
    float32 pin_cooldown_seconds         = 5.0f;
    float32 backstep_distance            = 150.0f;
    float32 backstep_seconds             = 0.6f;
    float32 backstep_windup_seconds      = 0.12f;
    float32 backstep_recovery_seconds    = 0.1f;
    float32 backstep_pivot_height        = 13.0f;
    float32 backstep_hop_height          = 6.0f;
    std::array<float32, 37> backstep_floor{
        0.00f, -2.62f, -4.22f, -4.65f, -5.18f, -5.95f, -7.08f, -10.47f,
        -14.46f, -19.69f, -23.70f, -26.33f, -27.51f, -27.26f, -26.09f, -25.42f,
        -23.73f, -21.03f, -17.97f, -16.07f, -13.95f, -11.48f, -8.94f, -7.14f,
        -6.10f, -5.01f, -3.91f, -2.85f, -1.86f, -0.95f, -0.15f, 0.53f,
        0.99f, 1.16f, 1.04f, 0.71f, 0.42f,
    };
    float32 backstep_multiplier          = 1.0f;
    float32 backstep_cost                = 15.0f;
    float32 backstep_cooldown_seconds    = 8.0f;
    float32 arrow_keep_ground            = 0.85f;
    float32 arrow_keep_body              = 0.85f;
    float32 dry_flash_seconds            = 0.6f;
};

struct bow_moves_component final {
    [[nodiscard]] auto has_nocked_arrow() const -> bool {
        return nocked_arrow_.is_valid();
    }

    [[nodiscard]] auto get_bow_phase() const -> bow_phase {
        return phase_;
    }

    [[nodiscard]] auto get_draw_share() const -> float32 {
        return draw_share_;
    }

    [[nodiscard]] auto get_shot_power() const -> float32 {
        return shot_power_;
    }

    [[nodiscard]] auto get_arrows_loosed() const -> uint32 {
        return arrows_loosed_;
    }

    [[nodiscard]] auto is_aiming() const -> bool {
        return aiming_;
    }

    [[nodiscard]] auto get_ability() const -> bow_ability {
        return ability_;
    }

    [[nodiscard]] auto get_volley_count() const -> uint32 {
        return volley_count_;
    }

    [[nodiscard]] auto get_pin_count() const -> uint32 {
        return pin_count_;
    }

    [[nodiscard]] auto get_backstep_count() const -> uint32 {
        return backstep_count_;
    }

    [[nodiscard]] auto get_refused_count() const -> uint32 {
        return refused_count_;
    }

    [[nodiscard]] auto get_moves() const -> const bow_table& {
        return moves_;
    }

    [[nodiscard]] auto get_dry_count() const -> uint32 {
        return dry_count_;
    }

    [[nodiscard]] auto get_dry_seconds_left() const -> float32 {
        return dry_seconds_;
    }

private:
    friend class bow_moves_system;

    ecs::entity nocked_arrow_;
    bow_table moves_;
    bow_phase phase_         = bow_phase::rest;
    float32 draw_seconds_    = 0.0f;
    float32 draw_share_      = 0.0f;
    float32 shot_power_      = 0.0f;
    float32 release_seconds_ = 0.0f;
    press_buffer attack_buffered_;
    uint32 arrows_loosed_    = 0;
    bool draw_ready_         = false;
    bool release_fired_      = false;
    bool arrow_loosed_       = false;
    bool cancel_open_        = false;
    bool aiming_             = false;
    bool draw_owed_          = false;

    vec3f backstep_facing_{0.0f, 0.0f, 1.0f};
    press_buffer volley_buffered_;
    press_buffer pin_buffered_;
    press_buffer backstep_buffered_;
    float32 ability_seconds_   = 0.0f;
    uint32 volley_count_       = 0;
    uint32 pin_count_          = 0;
    uint32 backstep_count_     = 0;
    uint32 refused_count_      = 0;
    uint32 dry_count_          = 0;
    float32 dry_seconds_       = 0.0f;
    bow_ability ability_       = bow_ability::none;
    bool ability_fired_        = false;
};

class bow_moves_system final {
public:
    static constexpr std::string_view system_name = "bow_moves";

    bow_moves_system(ecs::world& w, asset::asset_storage& assets);

    auto update(float32 delta_time) -> void;

    auto grant(ecs::entity fighter, const bow_table& moves = {}) -> void;
    auto revoke(ecs::entity fighter) -> void;
    [[nodiscard]] auto as_move_set() -> move_set;

    [[nodiscard]] auto arrows_left(ecs::entity fighter) const -> std::optional<uint32>;

    [[nodiscard]] auto tuning() -> bow_tuning& {
        return tuning_;
    }

    [[nodiscard]] auto tuning() const -> const bow_tuning& {
        return tuning_;
    }

private:
    enum class bow_chore : uint8 {
        nock,
        unnock,
        loose,
        volley,
        pin,
        backstep,
    };

    struct pending_chore {
        ecs::entity fighter;
        bow_chore chore;
    };

    struct bearing {
        bool on_feet        = false;
        bool held           = false;
        bool action_playing = false;
    };

    auto draw_(
        ecs::entity ent, bow_moves_component& state, const bearing& now, float32 delta_time
    ) -> void;
    static auto rest_(bow_moves_component& state) -> void;
    auto drop_draw_(ecs::entity ent, bow_moves_component& state) -> void;
    auto nock_(ecs::entity fighter) const -> void;
    auto unnock_(ecs::entity fighter) const -> void;
    auto loose_(ecs::entity fighter) const -> void;
    auto shoot_(ecs::entity fighter, float32 yaw_degrees, const strike_weight& weight) -> void;
    [[nodiscard]] auto has_arrows_(ecs::entity fighter, uint32 wanted) const -> bool;
    auto take_arrows_(ecs::entity fighter, uint32 wanted) const -> uint32;
    [[nodiscard]] auto arrow_left_behind_() const -> std::optional<uint32>;
    auto run_dry_(bow_moves_component& state) const -> void;
    auto cast_(
        ecs::entity ent, bow_moves_component& state, const input_frame& frame, bool free_hands,
        float32 delta_time
    ) -> void;
    [[nodiscard]] auto sighted_heading_(
        const control_component& input, const vec3f& feet, const vec3f& from, ecs::entity fighter
    ) const -> vec3f;
    [[nodiscard]] auto arrow_boxes_() -> const std::vector<ecs::collider_box>&;

    ecs::world* world_;
    asset::asset_storage* assets_;
    std::vector<pending_chore> chores_;
    std::optional<std::vector<ecs::collider_box>> arrow_boxes_cache_;
    bow_tuning tuning_;
};

}  // namespace vw::game
