#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

import std;

import vw.core;
import vw.gfx.window;
import vw.world.content;
import vw.world;
import vw.game;
import vw.game.client;
import vw.gfx;

using namespace vw;
using keyboard::keys;

namespace {

struct game_world {
    ecs::world world;
    vw::content::vox_parser_plain parser;
    vw::content::model_library library{
        world.resource<vw::content::model_registry>(), world.voxel_types(), VW_ASSET_DIR
    };
    vw::content::asset_storage assets{parser, library};

    game_world() {
        gfx::install_presentation(world);
        client::install_systems(world, assets);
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
    "a held key shows as held in every frame and as pressed once", "[game][input]"
) {
    client::input_mapper mapper;

    mapper.key(keys::SPACE, true);

    const auto first = mapper.take_frame();
    REQUIRE(first.is_held(game::command_action::jump));
    REQUIRE(first.was_pressed(game::command_action::jump));

    const auto second = mapper.take_frame();
    REQUIRE(second.is_held(game::command_action::jump));
    REQUIRE_FALSE(second.was_pressed(game::command_action::jump));

    mapper.key(keys::SPACE, false);

    const auto third = mapper.take_frame();
    REQUIRE_FALSE(third.is_held(game::command_action::jump));
}

TEST_CASE(
    "a tap between two frames is not lost", "[game][input]"
) {
    client::input_mapper mapper;

    mapper.button(mouse::buttons::LEFT, true);
    mapper.button(mouse::buttons::LEFT, false);

    const auto frame = mapper.take_frame();
    REQUIRE(frame.was_pressed(game::command_action::attack));
    REQUIRE_FALSE(frame.is_held(game::command_action::attack));
    REQUIRE_FALSE(mapper.take_frame().was_pressed(game::command_action::attack));
}

TEST_CASE(
    "letting a key go is reported once", "[game][input]"
) {
    client::input_mapper mapper;

    mapper.key(keys::SPACE, true);
    REQUIRE_FALSE(mapper.take_frame().was_released(game::command_action::jump));

    mapper.key(keys::SPACE, false);
    REQUIRE(mapper.take_frame().was_released(game::command_action::jump));
    REQUIRE_FALSE(mapper.take_frame().was_released(game::command_action::jump));
}

TEST_CASE(
    "a tap carries both its press and its release", "[game][input]"
) {
    client::input_mapper mapper;

    mapper.key(keys::Q, true);
    mapper.key(keys::Q, false);

    const auto frame = mapper.take_frame();
    REQUIRE(frame.was_pressed(game::command_action::ability_1));
    REQUIRE(frame.was_released(game::command_action::ability_1));
    REQUIRE_FALSE(frame.is_held(game::command_action::ability_1));
}

TEST_CASE(
    "an action on two keys ends when the last of them is let go", "[game][input]"
) {
    auto bindings = client::default_input_bindings();
    bindings.key_actions.push_back({keys::ENTER, client::input_action::jump});
    client::input_mapper mapper{std::move(bindings)};

    mapper.key(keys::SPACE, true);
    static_cast<void>(mapper.take_frame());

    mapper.key(keys::ENTER, true);
    auto frame = mapper.take_frame();
    REQUIRE_FALSE(frame.was_pressed(game::command_action::jump));

    mapper.key(keys::SPACE, false);
    frame = mapper.take_frame();
    REQUIRE(frame.is_held(game::command_action::jump));
    REQUIRE_FALSE(frame.was_released(game::command_action::jump));

    mapper.key(keys::ENTER, false);
    frame = mapper.take_frame();
    REQUIRE_FALSE(frame.is_held(game::command_action::jump));
    REQUIRE(frame.was_released(game::command_action::jump));
}

TEST_CASE(
    "a repeated key down does not press the action again", "[game][input]"
) {
    client::input_mapper mapper;

    mapper.key(keys::KEY_1, true);
    static_cast<void>(mapper.take_frame());
    mapper.key(keys::KEY_1, true);

    REQUIRE_FALSE(mapper.take_frame().was_pressed(game::command_action::pocket_1));
}

TEST_CASE(
    "move keys make a unit direction", "[game][input]"
) {
    client::input_mapper mapper;

    mapper.key(keys::W, true);
    auto frame = mapper.take_frame();
    REQUIRE(frame.move_forward == 1.0F);
    REQUIRE(frame.move_right == 0.0F);

    mapper.key(keys::D, true);
    frame = mapper.take_frame();
    REQUIRE(frame.move_forward == Catch::Approx(std::sqrt(0.5F)));
    REQUIRE(frame.move_right == Catch::Approx(std::sqrt(0.5F)));

    mapper.key(keys::S, true);
    frame = mapper.take_frame();
    REQUIRE(frame.move_forward == 0.0F);
    REQUIRE(frame.move_right == 1.0F);
}

TEST_CASE(
    "the cursor turns the look and the pitch stays within its limits", "[game][input]"
) {
    client::input_settings settings{
        .look_degrees_per_count     = 0.5F,
        .look_pitch_min_degrees     = -40.0F,
        .look_pitch_max_degrees     = 10.0F,
        .initial_look_yaw_degrees   = 90.0F,
        .initial_look_pitch_degrees = 0.0F,
    };
    client::input_mapper mapper{client::default_input_bindings(), settings};

    mapper.cursor_at(100.0, 100.0);
    auto frame = mapper.take_frame();
    REQUIRE(frame.look_yaw_degrees == 90.0F);
    REQUIRE(frame.look_pitch_degrees == 0.0F);

    mapper.cursor_at(120.0, 110.0);
    frame = mapper.take_frame();
    REQUIRE(frame.look_yaw_degrees == Catch::Approx(100.0F));
    REQUIRE(frame.look_pitch_degrees == Catch::Approx(-5.0F));

    mapper.cursor_at(120.0, 1000.0);
    REQUIRE(mapper.take_frame().look_pitch_degrees == -40.0F);

    mapper.cursor_at(120.0, -1000.0);
    REQUIRE(mapper.take_frame().look_pitch_degrees == 10.0F);
}

TEST_CASE(
    "a dropped cursor does not jump the look when it comes back", "[game][input]"
) {
    client::input_mapper mapper;

    mapper.cursor_at(0.0, 0.0);
    const auto before = mapper.take_frame();

    mapper.drop_cursor();
    mapper.cursor_at(900.0, 0.0);

    REQUIRE(mapper.take_frame().look_yaw_degrees == before.look_yaw_degrees);
}

TEST_CASE(
    "scroll is handed out once", "[game][input]"
) {
    client::input_mapper mapper;

    mapper.scroll(1.0F);
    mapper.scroll(2.0F);

    static_cast<void>(mapper.take_frame());

    REQUIRE(mapper.take_zoom() == 3.0F);
    REQUIRE(mapper.take_zoom() == 0.0F);
}

TEST_CASE(
    "a peeked frame keeps the presses for the tick", "[game][input]"
) {
    client::input_mapper mapper;

    mapper.button(mouse::buttons::LEFT, true);

    REQUIRE(mapper.peek_frame().was_pressed(game::command_action::attack));
    REQUIRE(mapper.take_frame().was_pressed(game::command_action::attack));
    REQUIRE_FALSE(mapper.take_frame().was_pressed(game::command_action::attack));
}

TEST_CASE(
    "a rebound key drives the action", "[game][input]"
) {
    auto bindings = client::default_input_bindings();
    bindings.key_actions.push_back({keys::E, client::input_action::attack});
    client::input_mapper mapper{std::move(bindings)};

    mapper.key(keys::E, true);

    REQUIRE(mapper.take_frame().was_pressed(game::command_action::attack));
}

TEST_CASE(
    "released input holds nothing", "[game][input]"
) {
    client::input_mapper mapper;

    mapper.key(keys::W, true);
    mapper.key(keys::SPACE, true);
    mapper.release_all();

    const auto frame = mapper.take_frame();
    REQUIRE(frame.move_forward == 0.0F);
    REQUIRE(frame.held == 0);
    REQUIRE(frame.pressed == 0);
    REQUIRE(frame.was_released(game::command_action::jump));
}

TEST_CASE(
    "the look vectors follow the yaw", "[game][input]"
) {
    const client::input_frame north{.look_yaw_degrees = 0.0F};
    REQUIRE(north.look_forward_flat().z == Catch::Approx(1.0F));
    REQUIRE(north.look_right_flat().x == Catch::Approx(1.0F));

    const client::input_frame east{.look_yaw_degrees = 90.0F};
    REQUIRE(east.look_forward_flat().x == Catch::Approx(1.0F));
    REQUIRE(east.look_right_flat().z == Catch::Approx(-1.0F));
}

TEST_CASE(
    "the local frame reaches the controlled entity each tick", "[game][input]"
) {
    game_world g;
    auto& input = g.world.system<client::local_control_system>();

    const auto ent = g.world.create().get_entity();
    input.control_locally(ent);
    REQUIRE(input.locally_controlled() == ent);

    input.mapper().key(keys::W, true);
    g.world.step();

    const auto& frame = g.world.get<game::control_component>(ent).frame;
    REQUIRE(frame.move_forward == 1.0F);

    input.mapper().key(keys::W, false);
    g.world.step();

    REQUIRE(g.world.get<game::control_component>(ent).frame.move_forward == 0.0F);
}

TEST_CASE(
    "only the locally controlled body views the world", "[game][input]"
) {
    game_world g;
    g.assets.load_prefab("p_humanoid", vw::content::asset_ref{"prefabs/p_humanoid.vox"});
    auto& input = g.world.system<client::local_control_system>();

    const auto first  = g.world.system<game::humanoid_system>().spawn();
    const auto second = g.world.system<game::humanoid_system>().spawn();
    REQUIRE_FALSE(g.world.has<ecs::world_view_component>(first));
    REQUIRE_FALSE(g.world.has<ecs::world_view_component>(second));

    input.control_locally(first);
    REQUIRE(g.world.has<ecs::world_view_component>(first));
    REQUIRE_FALSE(g.world.has<ecs::world_view_component>(second));

    input.control_locally(second);
    REQUIRE_FALSE(g.world.has<ecs::world_view_component>(first));
    REQUIRE(g.world.has<ecs::world_view_component>(second));

    input.control_locally(ecs::invalid_entity);
    REQUIRE_FALSE(g.world.has<ecs::world_view_component>(second));
}

TEST_CASE(
    "the length of a hold is counted while it lasts and kept for the release", "[game][input]"
) {
    game_world g;
    auto& input = g.world.system<client::local_control_system>();

    const auto ent = g.world.create().get_entity();
    input.control_locally(ent);

    const auto held_for = [&] {
        return g.world.get<game::control_component>(ent).hold_ticks(game::command_action::block);
    };

    input.mapper().button(mouse::buttons::RIGHT, true);
    g.world.step();
    REQUIRE(held_for() == 0);

    run_ticks(g, 15);
    REQUIRE(held_for() == 15);
    REQUIRE(
        g.world.get<game::control_component>(ent).hold_seconds(game::command_action::block) ==
        Catch::Approx(0.25F)
    );

    run_ticks(g, 30);
    REQUIRE(held_for() == 45);

    input.mapper().button(mouse::buttons::RIGHT, false);
    g.world.step();
    REQUIRE(
        g.world.get<game::control_component>(ent).frame.was_released(game::command_action::block)
    );
    REQUIRE(held_for() == 45);

    g.world.step();
    REQUIRE(held_for() == 0);
}

TEST_CASE(
    "a tap has no length", "[game][input]"
) {
    game_world g;
    auto& input = g.world.system<client::local_control_system>();

    const auto ent = g.world.create().get_entity();
    input.control_locally(ent);

    input.mapper().key(keys::Q, true);
    input.mapper().key(keys::Q, false);
    g.world.step();

    const auto& state = g.world.get<game::control_component>(ent);
    REQUIRE(state.frame.was_released(game::command_action::ability_1));
    REQUIRE(state.hold_ticks(game::command_action::ability_1) == 0);
}

TEST_CASE(
    "the mapper carries the aim origin and the focus into the frame", "[game][input]"
) {
    game_world g;
    auto& input = g.world.system<client::local_control_system>();

    const auto ent    = g.world.create().get_entity();
    const auto target = g.world.create().get_entity();
    input.control_locally(ent);

    input.mapper().aim_from({1.0F, 2.0F, 3.0F});
    input.mapper().focus_on(target);
    g.world.step();

    const auto& frame = g.world.get<game::control_component>(ent).frame;
    REQUIRE(frame.tick == g.world.tick_count());
    REQUIRE(frame.aim_origin == vec3f{1.0F, 2.0F, 3.0F});
    REQUIRE(frame.focus == target);
}

TEST_CASE(
    "client interface actions do not become game commands", "[client][input]"
) {
    client::input_frame frame;
    frame.held = client::action_bit(client::input_action::inventory) |
        client::action_bit(client::input_action::compass);
    frame.pressed                     = frame.held;
    const game::command_frame command = client::to_command_frame(frame);
    CHECK(command.held == 0);
    CHECK(command.pressed == 0);
    CHECK(command.released == 0);
}

namespace {

class attacking_tactic final : public game::brain_tactic {
public:
    explicit attacking_tactic(
        uint32& calls
    )
        : calls_{&calls} {}
    auto decide(
        game::brain_context&, ecs::entity, game::brain_component&, float32
    ) -> game::brain_wish override {
        ++*calls_;
        return {.strike = true};
    }

private:
    uint32* calls_;
};

}  // namespace

TEST_CASE(
    "local controls keep priority over brain held actions on the same fighter",
    "[client][input][brain]"
) {
    game_world fixture;
    fixture.assets.load_prefab("p_humanoid", vw::content::asset_ref{"prefabs/p_humanoid.vox"});
    const auto fighter = fixture.world.system<game::fighter_system>().spawn();
    auto& brains       = fixture.world.system<game::brain_system>();
    uint32 calls       = 0;
    brains.add_tactic(game::brain_behavior::melee, std::make_unique<attacking_tactic>(calls));
    brains.grant(fighter);
    auto& local = fixture.world.system<client::local_control_system>();
    local.control_locally(fighter);
    fixture.world.step();
    REQUIRE(calls == 1);
    REQUIRE(
        (fixture.world.get<game::brain_component>(fighter).held &
         game::action_bit(game::command_action::attack)) != 0
    );
    CHECK_FALSE(fixture.world.get<game::control_component>(fighter).frame.is_held(
        game::command_action::attack
    ));
    local.mapper().button(mouse::buttons::RIGHT, true);
    fixture.world.step();
    const auto& command = fixture.world.get<game::control_component>(fighter).frame;
    CHECK(command.is_held(game::command_action::block));
    CHECK_FALSE(command.is_held(game::command_action::attack));
}
