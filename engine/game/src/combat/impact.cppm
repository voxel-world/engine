export module vw.game:combat.impact;

import std;

import vw.core;
import vw.world;

export namespace vw::game {

class impact_system;

struct impact_tuning final {
    float32 light_stop_seconds = 0.06f;
    float32 heavy_stop_seconds = 0.08f;
    float32 crit_stop_scale    = 2.0f;
};

struct impact_component final {
    using written_by = impact_system;

    vec3f pending_push{0.0f, 0.0f, 0.0f};
    uint32 pushes = 0;
};

class impact_system final {
public:
    static constexpr std::string_view system_name = "impact";

    explicit impact_system(ecs::world& w);

    auto update(float32 delta_time) -> void;

    [[nodiscard]] auto tuning() -> impact_tuning& {
        return tuning_;
    }

private:
    struct due_push {
        ecs::entity fighter;
        vec3f impulse{0.0f, 0.0f, 0.0f};
    };

    [[nodiscard]] auto felt_by_(ecs::entity fighter) -> impact_component*;

    ecs::world* world_;
    impact_tuning tuning_;
    std::vector<due_push> pushes_;
    ecs::tick_event_cursor blow_cursor_;
};

}  // namespace vw::game
