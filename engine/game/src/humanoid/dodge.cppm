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
    // см. docs/ENGINE.md#высота-переката
    std::array<float32, 49> roll_floor{
        0.00f, -0.38f, -1.14f, -2.33f, -3.45f, -3.74f, -3.83f, -3.82f,
        -3.79f, -3.69f, -3.54f, -3.34f, -3.07f, -5.65f, -10.39f, -13.83f,
        -15.82f, -19.24f, -22.43f, -24.13f, -25.61f, -26.86f, -26.55f, -24.83f,
        -21.91f, -18.06f, -13.55f, -9.79f, -7.31f, -5.73f, -4.04f, -2.33f,
        -0.67f, -0.30f, -0.12f, -0.06f, -0.10f, -0.24f, -0.37f, -0.42f,
        -0.40f, -0.33f, -0.23f, -0.12f, -0.03f, -0.14f, -0.16f, -0.15f,
        -0.14f,
    };
    dodge_kind dodge                 = dodge_kind::roll;
    float32 dash_distance            = 75.0f;
    float32 dash_seconds             = 0.25f;
    float32 dash_recovery_seconds    = 0.05f;
    uint32 stamina_segments          = 1;
    float32 stamina_segment          = 100.0f;
    float32 stamina_regen            = 85.0f;
    float32 stamina_regen_delay      = 0.4f;
    float32 sprint_stamina           = 20.0f;

    [[nodiscard]] auto most_stamina() const -> float32 {
        return stamina_segment * static_cast<float32>(stamina_segments);
    }
};

[[nodiscard]] auto floor_at(std::span<const float32> floor, float32 position) -> float32;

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

    [[nodiscard]] auto get_stamina() const -> float32 {
        return stamina_;
    }

    [[nodiscard]] auto get_stamina_rest_left() const -> float32 {
        return rest_left_;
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
    float32 stamina_       = 0.0f;
    float32 rest_left_     = 0.0f;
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
    auto drain(ecs::entity fighter, float32 amount) -> bool;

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
