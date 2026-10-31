export module vw.game:brain.ranged;

import std;

import vw.core;
import vw.ecs;
import :brain.mind;

// см. docs/architecture/game-ai.md#ии-и-арена
export namespace vw::game {

class ranged_tactic final : public brain_tactic {
public:
    [[nodiscard]] auto decide(brain_context& context, ecs::entity ent, brain_component& mind, float32 delta_time)
        -> brain_wish override;

    [[nodiscard]] auto aims() const -> bool override {
        return true;
    }

private:
    static auto refill_(brain_context& context, ecs::entity ent) -> void;
    [[nodiscard]] static auto fire_line_(const brain_context& context, const vec3f& feet, const seen_fighter& target)
        -> bool;
    [[nodiscard]] static auto fire_spot_near_(
        brain_context& context, ecs::entity ent, const seen_fighter& self, const seen_fighter& target,
        const brain_profile& profile, float32 least_range
    ) -> std::optional<vec3f>;
};

}  // namespace vw::game
