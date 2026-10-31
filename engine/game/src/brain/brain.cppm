export module vw.game:brain;

import std;

import vw.core;
import vw.ecs;
import vw.world;
import :input.mapper;
export import :brain.path;
export import :brain.mind;
export import :brain.melee;
export import :brain.ranged;

// см. docs/architecture/game-ai.md#ии-и-арена
export namespace vw::game {

class brain_system final {
public:
    static constexpr std::string_view system_name = "brain";

    explicit brain_system(ecs::world& w);

    auto update(float32 delta_time) -> void;

    auto grant(ecs::entity fighter, const brain_profile& profile = {}) -> void;
    auto revoke(ecs::entity fighter) -> void;
    auto follow(ecs::entity fighter, ecs::entity leader) -> void;
    auto set_asleep(ecs::entity fighter, bool asleep) -> void;
    auto add_tactic(brain_behavior behavior, std::unique_ptr<brain_tactic> tactic) -> void;

    [[nodiscard]] auto paths() -> path_search& {
        return context_.paths();
    }

    [[nodiscard]] auto crowd() -> brain_crowd& {
        return context_.crowd();
    }

private:
    struct written_frame final {
        ecs::entity fighter;
        input_frame frame;
    };

    ecs::world* world_;
    brain_context context_;
    std::array<std::unique_ptr<brain_tactic>, brain_behavior_count> tactics_;
    std::vector<written_frame> frames_;
    ecs::tick_event_cursor blow_cursor_;
};

}  // namespace vw::game
