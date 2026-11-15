#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

import std;

import vw.core;
import vw.world.content;
import vw.world;
import vw.game;

using namespace vw;

namespace {

struct game_world {
    ecs::world world;
    vw::content::vox_parser_plain parser;
    vw::content::model_library library{
        world.resource<vw::content::model_registry>(), world.voxel_types(), VW_ASSET_DIR
    };
    vw::content::asset_storage assets{parser, library};

    game_world() {
        game::install_systems(world, assets);
    }
};

auto run_ticks(
    game_world& g, int32 count
) -> void {
    for (int32 tick = 0; tick < count; ++tick) {
        g.world.step();
    }
}

}  // namespace

TEST_CASE(
    "a frame that is not renewed keeps what is held and drops its edges", "[game][input]"
) {
    game_world g;
    auto& input = g.world.system<game::control_system>();

    const auto remote = g.world.create().with<game::control_component>().get_entity();

    game::command_frame frame;
    frame.move_forward = 1.0F;
    frame.held         = game::action_bit(game::command_action::block);
    frame.pressed      = game::action_bit(game::command_action::block);
    input.submit(remote, frame);

    g.world.step();
    const auto& state = g.world.get<game::control_component>(remote);
    REQUIRE(state.frame.was_pressed(game::command_action::block));

    run_ticks(g, 15);
    REQUIRE_FALSE(state.frame.was_pressed(game::command_action::block));
    REQUIRE(state.frame.is_held(game::command_action::block));
    REQUIRE(state.frame.move_forward == 1.0F);
    REQUIRE(state.hold_ticks(game::command_action::block) == 15);
}

TEST_CASE(
    "a submitted frame drives an entity that is not local", "[game][input]"
) {
    game_world g;
    auto& input = g.world.system<game::control_system>();

    const auto remote = g.world.create().with<game::control_component>().get_entity();

    game::command_frame frame;
    frame.move_right = 1.0F;
    input.submit(remote, frame);
    g.world.step();

    REQUIRE(g.world.get<game::control_component>(remote).frame.move_right == 1.0F);
}

TEST_CASE(
    "a frame numbered for a later tick waits for that tick", "[game][input]"
) {
    game_world g;
    auto& input = g.world.system<game::control_system>();

    const auto remote = g.world.create().with<game::control_component>().get_entity();

    game::command_frame frame;
    frame.tick       = 3;
    frame.move_right = 1.0F;
    input.submit(remote, frame);

    const auto& state = g.world.get<game::control_component>(remote);
    run_ticks(g, 2);
    REQUIRE(state.frame.move_right == 0.0F);

    g.world.step();
    REQUIRE(state.frame.move_right == 1.0F);
    REQUIRE(state.frame.tick == 3);
}

TEST_CASE(
    "frames that came late are applied together on the next tick", "[game][input]"
) {
    game_world g;
    auto& input = g.world.system<game::control_system>();

    const auto remote = g.world.create().with<game::control_component>().get_entity();
    run_ticks(g, 5);

    game::command_frame jumped;
    jumped.tick    = 2;
    jumped.held    = game::action_bit(game::command_action::jump);
    jumped.pressed = game::action_bit(game::command_action::jump);
    input.submit(remote, jumped);

    game::command_frame blocked;
    blocked.tick     = 4;
    blocked.held     = game::action_bit(game::command_action::block);
    blocked.pressed  = game::action_bit(game::command_action::block);
    blocked.released = game::action_bit(game::command_action::jump);
    input.submit(remote, blocked);

    g.world.step();
    const auto& frame = g.world.get<game::control_component>(remote).frame;
    REQUIRE(frame.tick == 6);
    REQUIRE(frame.was_pressed(game::command_action::jump));
    REQUIRE(frame.was_released(game::command_action::jump));
    REQUIRE(frame.was_pressed(game::command_action::block));
    REQUIRE_FALSE(frame.is_held(game::command_action::jump));
    REQUIRE(frame.is_held(game::command_action::block));
}
