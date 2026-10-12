export module vw.game:humanoid.dodge;

import std;

import vw.core;
import vw.ecs;
import vw.world;

export namespace vw::game {

class dodge_system;

enum class dodge_kind : uint8 {
    roll,
    dash,
};

struct dodge_tuning final {
    float32 roll_distance            = 100.0f;
    float32 roll_seconds             = 0.75f;
    float32 roll_recovery_seconds    = 0.05f;
    float32 roll_pivot_height        = 13.0f;
    float32 roll_dive_seconds        = 0.2f;
    float32 roll_dive_degrees        = 40.0f;
    float32 roll_dive_lift           = 1.5f;
    float32 roll_height_rise_seconds = 0.02f;
    float32 roll_height_fall_seconds = 0.06f;
    dodge_kind dodge                 = dodge_kind::roll;
    float32 dash_distance            = 75.0f;
    float32 dash_seconds             = 0.25f;
    float32 dash_recovery_seconds    = 0.05f;
    uint32 dodge_charges             = 1;
    float32 dodge_recharge_seconds   = 1.2f;
};

struct dodge_component final {
    [[nodiscard]] auto is_dodging() const -> bool {
        return dodging_ && !ended_;
    }

    [[nodiscard]] auto is_mid_dodge() const -> bool {
        return dodging_;
    }

    [[nodiscard]] auto has_just_started() const -> bool {
        return started_;
    }

    [[nodiscard]] auto is_rolling() const -> bool {
        return is_dodging() && kind_ == dodge_kind::roll;
    }

    [[nodiscard]] auto is_dashing() const -> bool {
        return is_dodging() && kind_ == dodge_kind::dash;
    }

    [[nodiscard]] auto get_dodge_kind() const -> dodge_kind {
        return kind_;
    }

    [[nodiscard]] auto get_dodge_direction() const -> const vec3f& {
        return facing_;
    }

    [[nodiscard]] auto is_invulnerable() const -> bool {
        return invulnerable_;
    }

    [[nodiscard]] auto get_dodge_charges() const -> uint32 {
        return charges_;
    }

    [[nodiscard]] auto get_dodge_recharge_left() const -> float32 {
        return recharge_left_;
    }

    [[nodiscard]] auto get_dodge_count() const -> uint32 {
        return count_;
    }

    [[nodiscard]] auto is_barred() const -> bool {
        return barred_;
    }

private:
    friend class dodge_system;

    vec3f facing_{0.0f, 0.0f, 1.0f};
    float32 elapsed_       = 0.0f;
    float32 roll_height_   = 0.0f;
    float32 buffered_      = -1.0f;
    float32 recharge_left_ = 0.0f;
    uint32 charges_        = 1;
    uint32 count_          = 0;
    dodge_kind kind_       = dodge_kind::roll;
    std::optional<dodge_kind> own_;
    bool dodging_          = false;
    bool ended_            = false;
    bool started_          = false;
    bool invulnerable_     = false;
    bool barred_           = false;
};

class dodge_system final {
public:
    static constexpr std::string_view system_name = "dodge";

    explicit dodge_system(ecs::world& w);

    auto update(float32 delta_time) -> void;

    auto grant(ecs::entity fighter, std::optional<dodge_kind> own = std::nullopt) -> void;
    auto change(ecs::entity fighter, dodge_kind own, bool barred) -> void;

    [[nodiscard]] auto tuning() -> dodge_tuning& {
        return tuning_;
    }

    [[nodiscard]] auto tuning() const -> const dodge_tuning& {
        return tuning_;
    }

private:
    ecs::world* world_;
    dodge_tuning tuning_;
};

}  // namespace vw::game
