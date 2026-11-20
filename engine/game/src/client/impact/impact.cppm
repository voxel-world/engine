export module vw.game.client:impact;

import std;

import vw.core;
import vw.game;
import vw.world;

namespace vw::client {
using namespace ::vw::game;
}

export namespace vw::client {

class presentation_impact_system;

struct presentation_impact_tuning final {
    color_id warning_color = color_ids::amber[5];
    float32 flash_seconds  = 0.05f;
    color_id flash_color   = color_ids::red[6];
    float32 shake_seconds  = 0.25f;
    float32 shake_distance = 1.0f;
};

struct presentation_impact_component final {
    using written_by = presentation_impact_system;

    [[nodiscard]] auto get_flash_strength() const -> float32 {
        return flash_seconds > 0.0f ? math::clamp(flash_left / flash_seconds, 0.0f, 1.0f) : 0.0f;
    }

    float32 flash_left    = 0.0f;
    float32 flash_seconds = 0.0f;
    float32 shake         = 0.0f;
    color_id flash_color;
    bool flashing = false;
};

class presentation_impact_system final {
public:
    static constexpr std::string_view system_name = "presentation_impact";

    explicit presentation_impact_system(ecs::world& w);

    auto update(float32 delta_time) -> void;

    [[nodiscard]] auto shake_of(ecs::entity fighter) const -> float32;

    [[nodiscard]] auto tuning() -> presentation_impact_tuning& {
        return tuning_;
    }

private:
    struct shown_flash {
        ecs::entity fighter;
        color_id color;
        float32 strength = 0.0f;
    };

    [[nodiscard]] auto felt_by_(ecs::entity fighter) -> presentation_impact_component*;
    auto show_(const shown_flash& flash) const -> void;

    ecs::world* world_;
    presentation_impact_tuning tuning_;
    std::vector<shown_flash> flashes_;
    ecs::tick_event_cursor blow_cursor_;
    ecs::tick_event_cursor warning_cursor_;
};

}  // namespace vw::client
