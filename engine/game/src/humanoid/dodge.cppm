export module vw.game:humanoid.dodge;

import std;

import vw.core;
import vw.ecs;
import vw.world;
import :humanoid.body;

export namespace vw::game {

class dodge_system;

enum class dodge_kind : uint8 {
    roll,
    dash,
    backstep,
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
    float32 backstep_distance        = 150.0f;
    float32 backstep_seconds         = 0.6f;
    float32 backstep_pivot_height    = 13.0f;
    float32 backstep_hop_height      = 6.0f;
    // см. docs/ENGINE.md#высота-переката
    std::array<float32, 37> backstep_floor{
        0.00f, -2.62f, -4.22f, -4.65f, -5.18f, -5.95f, -7.08f, -10.47f,
        -14.46f, -19.69f, -23.70f, -26.33f, -27.51f, -27.26f, -26.09f, -25.42f,
        -23.73f, -21.03f, -17.97f, -16.07f, -13.95f, -11.48f, -8.94f, -7.14f,
        -6.10f, -5.01f, -3.91f, -2.85f, -1.86f, -0.95f, -0.15f, 0.53f,
        0.99f, 1.16f, 1.04f, 0.71f, 0.42f,
    };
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

    [[nodiscard]] auto get_dodge_count() const -> uint32 {
        return count_;
    }

private:
    friend class dodge_system;

    vec3f facing_{0.0f, 0.0f, 1.0f};
    float32 elapsed_       = 0.0f;
    float32 roll_height_   = 0.0f;
    float32 buffered_      = -1.0f;
    uint32 count_          = 0;
    dodge_kind kind_       = dodge_kind::roll;
    std::optional<dodge_kind> own_;
    bool dodging_          = false;
    bool ended_            = false;
    bool started_          = false;
    bool invulnerable_     = false;
};

class dodge_system final {
public:
    static constexpr std::string_view system_name = "dodge";

    explicit dodge_system(ecs::world& w);

    auto update(float32 delta_time) -> void;

    auto grant(ecs::entity fighter, std::optional<dodge_kind> own = std::nullopt) -> void;
    auto change(ecs::entity fighter, dodge_kind own) -> void;
    auto start(ecs::entity fighter, dodge_kind kind, const vec3f& facing) -> bool;

    [[nodiscard]] auto tuning() -> dodge_tuning& {
        return tuning_;
    }

    [[nodiscard]] auto tuning() const -> const dodge_tuning& {
        return tuning_;
    }

private:
    auto move_(dodge_component& state, body_orders_component& orders, float32 delta_time) -> void;

    ecs::world* world_;
    dodge_tuning tuning_;
};

}  // namespace vw::game
