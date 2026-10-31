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

// см. docs/architecture/game-controls.md#ввод-движение-и-камера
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
    float32 backstep_windup_seconds      = 0.12f;
    float32 backstep_recovery_seconds    = 0.1f;
    float32 backstep_multiplier          = 1.0f;
    float32 backstep_cost                = 15.0f;
    float32 backstep_cooldown_seconds    = 8.0f;
    float32 arrow_keep_ground            = 0.85f;
    float32 arrow_keep_body              = 0.85f;
    float32 dry_flash_seconds            = 0.6f;
};

struct bow_moves_component final {
    using written_by = bow_moves_system;

    [[nodiscard]] auto has_nocked_arrow() const -> bool {
        return nocked_arrow.is_valid();
    }

    ecs::entity nocked_arrow;
    bow_table moves;
    bow_phase phase         = bow_phase::rest;
    float32 draw_seconds    = 0.0f;
    float32 draw_share      = 0.0f;
    float32 shot_power      = 0.0f;
    float32 release_seconds = 0.0f;
    press_buffer attack_buffered;
    uint32 arrows_loosed    = 0;
    bool draw_ready         = false;
    bool release_fired      = false;
    bool arrow_loosed       = false;
    bool cancel_open        = false;
    bool aiming             = false;
    bool draw_owed          = false;

    vec3f backstep_facing{0.0f, 0.0f, 1.0f};
    press_buffer volley_buffered;
    press_buffer pin_buffered;
    press_buffer backstep_buffered;
    float32 ability_seconds   = 0.0f;
    uint32 volley_count       = 0;
    uint32 pin_count          = 0;
    uint32 backstep_count     = 0;
    uint32 refused_count      = 0;
    uint32 dry_count          = 0;
    float32 dry_seconds       = 0.0f;
    bow_ability ability       = bow_ability::none;
    bool ability_fired        = false;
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
