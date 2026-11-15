#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

import std;
import vw.core;
import vw.world.content;
import vw.world;
import vw.game;

using namespace vw;

namespace {

struct simulation_world final {
    ecs::world world;
    vw::content::vox_parser_plain parser;
    vw::content::model_library library{
        world.resource<vw::content::model_registry>(), world.voxel_types(), VW_ASSET_DIR
    };
    vw::content::asset_storage assets{parser, library};

    simulation_world() {
        game::load_content(assets, {});
        game::install_systems(world, assets);
        auto grid = std::make_unique<ecs::world_grid>(world, 8);
        for (int32 z = -1; z <= 1; ++z) {
            for (int32 x = -1; x <= 1; ++x) {
                grid->register_column({x, z}, {});
            }
        }
        world.system<ecs::world_grid_system>().set_grid(std::move(grid));
        world.system<ecs::physics_system>().set_gravity(0.0F);
    }

    auto spawn(
        const vec3f& at, game::faction side = game::faction::players
    ) -> ecs::entity {
        const auto fighter = world.system<game::fighter_system>().spawn({.side = side});
        world.edit<ecs::transform_component>(fighter).set_position(at);
        return fighter;
    }

    auto step(
        uint32 count = 1
    ) -> void {
        for (uint32 index = 0; index < count; ++index) {
            world.step();
            world.clear_changed();
        }
    }
};

}  // namespace

TEST_CASE(
    "semantic movement commands advance humanoid physics without client systems",
    "[game][headless][commands]"
) {
    simulation_world fixture;
    const auto fighter = fixture.spawn({40.0F, 40.0F, 24.0F});
    fixture.step();
    const auto before = fixture.world.get<ecs::transform_component>(fighter).get_position();
    game::command_frame move{
        .tick             = fixture.world.tick_count() + 1,
        .move_forward     = 1.0F,
        .look_yaw_degrees = 0.0F,
    };
    fixture.world.system<game::control_system>().submit(fighter, move);
    fixture.step(30);
    const auto after = fixture.world.get<ecs::transform_component>(fighter).get_position();
    CHECK(after.z > before.z);
    CHECK(fixture.world.get<game::control_component>(fighter).frame.move_forward == 1.0F);
    CHECK(fixture.world.system<ecs::physics_system>().space().body_count() > 0);
    CHECK_FALSE(fixture.world.has<ecs::world_view_component>(fighter));
}

TEST_CASE(
    "combat retains hitstop and delayed physical push without presentation systems",
    "[game][headless][impact]"
) {
    simulation_world fixture;
    const auto attacker = fixture.spawn({40.0F, 40.0F, 24.0F});
    const auto target   = fixture.spawn({40.0F, 40.0F, 84.0F}, game::faction::undead);
    fixture.step();
    auto stats        = fixture.world.get<game::combat_stats_component>(attacker);
    stats.crit_chance = 0.0F;
    fixture.world.modify(attacker).with(game::combat_stats_component{stats});
    const int32 health_before = fixture.world.get<game::health_component>(target).health;
    const auto hit            = fixture.world.system<game::combat_system>().land({
                   .attacker = attacker,
                   .target   = target,
                   .push     = 60.0F,
    });
    REQUIRE(hit.result != game::blow_result::ignored);
    REQUIRE(hit.damage > 0);
    fixture.step();
    CHECK(fixture.world.get<game::health_component>(target).health < health_before);
    CHECK(
        fixture.world.get<game::body_status_component>(target).freeze_left == Catch::Approx(0.06F)
    );
    CHECK(
        fixture.world.get<game::body_status_component>(attacker).freeze_left == Catch::Approx(0.06F)
    );
    CHECK(fixture.world.get<game::impact_component>(target).pushes == 0);
    CHECK(math::length(fixture.world.get<game::impact_component>(target).pending_push) > 0.0F);
    fixture.step(10);
    CHECK(fixture.world.get<game::impact_component>(target).pushes == 1);
    CHECK(math::length(fixture.world.get<game::impact_component>(target).pending_push) == 0.0F);
}
