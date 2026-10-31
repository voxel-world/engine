export module vw.game:combat.push;

import std;

import vw.core;
import vw.ecs;
import vw.world;
import vw.physics;

// см. docs/architecture/physics.md#физика
export namespace vw::game {

struct body_push_tuning final {
    float32 blast_radius = 48.0f;
    float32 blast_speed  = 160.0f;
};

class body_push_system final {
public:
    static constexpr std::string_view system_name = "body_push";
    static constexpr std::size_t weapon_slot      = 3;

    explicit body_push_system(ecs::world& w);

    auto update(float32 delta_time) -> void;

    [[nodiscard]] auto tuning() -> body_push_tuning& {
        return tuning_;
    }

private:
    ecs::world* world_;
    body_push_tuning tuning_;
    std::vector<physics::oriented_box> boxes_;
    ecs::tick_event_cursor hit_cursor_;
};

}  // namespace vw::game
