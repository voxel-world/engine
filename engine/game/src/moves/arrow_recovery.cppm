export module vw.game:moves.arrow_recovery;

import std;

import vw.core;
import vw.ecs;
import vw.world;
import :items;

// см. docs/architecture/game-controls.md#ввод-движение-и-камера
export namespace vw::game {

struct arrow_recovery_tuning final {
    float32 reach      = 32.0f;
    float32 reach_up   = 32.0f;
    float32 reach_down = 16.0f;
};

class arrow_recovery_system final {
public:
    static constexpr std::string_view system_name = "arrow_recovery";

    explicit arrow_recovery_system(ecs::world& w);

    auto update(float32 delta_time) -> void;

    [[nodiscard]] auto tuning() -> arrow_recovery_tuning& {
        return tuning_;
    }

private:
    struct pinned_arrow final {
        ecs::entity arrow;
        vec3i cell{0, 0, 0};
    };

    auto keep_landed_() -> void;
    auto pin_(ecs::entity stuck, const item& thing, const vec3i& cell) -> void;
    auto loosen_pinned_() -> void;
    auto gather_() -> void;

    ecs::world* world_;
    arrow_recovery_tuning tuning_;
    std::vector<pinned_arrow> pinned_;
    std::vector<std::pair<ecs::entity, vec3f>> gatherers_;
    std::vector<std::pair<ecs::entity, ecs::entity>> gathered_;
    std::optional<uint64> pinned_serial_;
    ecs::tick_event_cursor kept_cursor_;
};

}  // namespace vw::game
