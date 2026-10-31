export module vw.game:combat.impact;

import std;

import vw.core;
import vw.ecs;
import vw.world;

// см. docs/architecture/game-ai.md#ии-и-арена
export namespace vw::game {

class impact_system;

struct impact_tuning final {
    float32 light_stop_seconds = 0.06f;
    float32 heavy_stop_seconds = 0.08f;
    float32 crit_stop_scale    = 2.0f;
    float32 flash_seconds      = 0.05f;
    voxel flash_color          = voxels::red[6];
    float32 shake_seconds      = 0.25f;
    float32 shake_distance     = 1.0f;
};

struct impact_component final {
    using written_by = impact_system;

    [[nodiscard]] auto get_flash_strength() const -> float32 {
        return flash_seconds > 0.0f ? math::clamp(flash_left / flash_seconds, 0.0f, 1.0f) : 0.0f;
    }

    vec3f pending_push{0.0f, 0.0f, 0.0f};
    float32 flash_left    = 0.0f;
    float32 flash_seconds = 0.0f;
    float32 shake         = 0.0f;
    uint32 pushes         = 0;
    voxel flash_color;
    bool flashing = false;
};

class impact_system final {
public:
    static constexpr std::string_view system_name = "impact";

    explicit impact_system(ecs::world& w);

    auto update(float32 delta_time) -> void;

    [[nodiscard]] auto shake_of(ecs::entity fighter) const -> float32;

    [[nodiscard]] auto tuning() -> impact_tuning& {
        return tuning_;
    }

private:
    struct shown_flash {
        ecs::entity fighter;
        voxel color;
        float32 strength = 0.0f;
    };

    struct due_push {
        ecs::entity fighter;
        vec3f impulse{0.0f, 0.0f, 0.0f};
    };

    [[nodiscard]] auto felt_by_(ecs::entity fighter) -> impact_component*;
    auto show_(const shown_flash& flash) const -> void;

    ecs::world* world_;
    impact_tuning tuning_;
    std::vector<shown_flash> flashes_;
    std::vector<due_push> pushes_;
    ecs::tick_event_cursor blow_cursor_;
};

}  // namespace vw::game
