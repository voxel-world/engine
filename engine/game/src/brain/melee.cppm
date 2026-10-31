export module vw.game:brain.melee;

import std;

import vw.core;
import vw.ecs;
import :brain.mind;

// см. docs/architecture/game-ai.md#ии-и-арена
export namespace vw::game {

class melee_tactic final : public brain_tactic {
public:
    [[nodiscard]] auto decide(brain_context& context, ecs::entity ent, brain_component& mind, float32 delta_time)
        -> brain_wish override;

    [[nodiscard]] auto takes_turns() const -> bool override {
        return true;
    }
};

}  // namespace vw::game
