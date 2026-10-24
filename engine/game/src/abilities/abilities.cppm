export module vw.game:abilities;

import std;

import vw.core;
import vw.ecs;
import :input.mapper;
import :combat.resource;

// см. docs/ENGINE.md#способности-бойца
export namespace vw::game {

struct ability_state final {
    std::string_view name;
    float32 cost         = 0.0f;
    float32 seconds_left = 0.0f;
    float32 seconds_full = 0.0f;
    float32 active_left  = 0.0f;
    bool held            = false;
    bool affordable      = true;
    bool stocked         = true;

    [[nodiscard]] auto is_ready() const -> bool {
        return held && affordable && stocked && seconds_left <= 0.0f && active_left <= 0.0f;
    }
};

using ability_states = std::array<ability_state, ability_slot_count>;

[[nodiscard]] auto abilities_of(const ecs::world& w, ecs::entity fighter) -> ability_states;
[[nodiscard]] auto action_of(ability_slot slot) -> input_action;

}  // namespace vw::game
