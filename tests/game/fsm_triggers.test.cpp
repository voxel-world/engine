#include <catch2/catch_test_macros.hpp>

import std;

import vw.core;
import vw.asset;

using namespace vw;

namespace {

auto action_machine() -> asset::voxf_data {
    auto read = asset::voxf_deserializer{}.deserialize(
        std::filesystem::path{VW_ASSET_DIR} / "fsm" / "humanoid_action.voxf"
    );
    REQUIRE(read.has_value());
    return std::move(*read);
}

auto hears(const asset::voxf_state& state, std::string_view trigger) -> bool {
    return std::ranges::contains(state.transitions, trigger, &asset::animation_fsm::transition_rule::trigger_name);
}

}  // namespace

// см. docs/architecture/game-combat.md#игра-и-бой
TEST_CASE("every state a sword ability may start from hears its trigger", "[game][fsm]") {
    const auto machine = action_machine();
    constexpr std::array<std::string_view, 14> open_states{
        "none", "attack_1", "attack_2", "attack_3", "block", "block_impact", "charged", "whirl_end", "pommel",
        "recoil", "charged_recoil", "pommel_recoil", "parry", "shield_charge",
    };
    constexpr std::array<std::string_view, 3> triggers{"attack", "whirl", "pommel"};

    for (const std::string_view name : open_states) {
        const auto state = std::ranges::find(machine.states, name, &asset::voxf_state::name);
        REQUIRE(state != machine.states.end());
        for (const std::string_view trigger : triggers) {
            INFO(name << " on " << trigger);
            CHECK(hears(*state, trigger));
        }
        if (name != "shield_charge") {
            INFO(name << " on shield_charge");
            CHECK(hears(*state, "shield_charge"));
        }
    }
}

TEST_CASE("a bow ability can follow another without waiting for its clip to end", "[game][fsm]") {
    const auto machine = action_machine();
    for (const std::string_view name : {"none", "bow_volley", "bow_pin", "bow_backstep"}) {
        const auto state = std::ranges::find(machine.states, name, &asset::voxf_state::name);
        REQUIRE(state != machine.states.end());
        for (const std::string_view trigger : {"volley", "pin", "bow_backstep"}) {
            INFO(name << " on " << trigger);
            CHECK(hears(*state, trigger));
        }
    }
}

TEST_CASE("the action machine still reads without problems", "[game][fsm]") {
    const auto machine = action_machine();
    for (const std::string& problem : asset::find_problems(machine)) {
        FAIL(problem);
    }
}
