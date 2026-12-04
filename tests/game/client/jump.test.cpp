#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>
#include <catch2/generators/catch_generators.hpp>

import std;

import vw.core;
import vw.gfx.window;
import vw.world.content;
import vw.world;
import vw.game;
import vw.game.client;
import vw.gfx;
import vw.testing;

using namespace vw;
using keyboard::keys;

namespace {

constexpr int32 units_per_voxel        = 8;
constexpr int32 game_units_per_voxel   = 16;
constexpr float32 display_tick_seconds = 0.016F;
constexpr float32 drop_height          = 9.4F;

struct grounded_world {
    ecs::world world;
    vw::content::model_library library{
        world.system<vw::ecs::model_system>().store(), world.catalog(), VW_ASSET_DIR
    };
    vw::content::asset_storage assets{testing::shelf().parser(), library};
    ecs::entity player;
    float32 tick_seconds;
    int32 units;

    explicit grounded_world(
        float32 tick = display_tick_seconds, int32 voxel_units = units_per_voxel
    )
        : tick_seconds{tick}, units{voxel_units} {
        auto& shelf = testing::shelf();
        shelf.load(assets, "p_humanoid", vw::content::asset_ref{"prefabs/p_humanoid.vox"});
        shelf.load(assets, "p_sword", vw::content::asset_ref{"prefabs/p_sword.vox"});
        shelf.load(assets, "p_shield", vw::content::asset_ref{"prefabs/p_shield.vox"});
        gfx::install_presentation(world);
        client::install_systems(world, assets);
        testing::lay_ground(world, {.units_per_voxel = units});

        player = world.system<game::fighter_system>().spawn();
        world.system<client::local_control_system>().control_locally(player);
        world.system<game::surface_placement_system>().place(player, {40.0F, 24.0F}, 1.0F);
    }

    auto tick() -> void {
        world.update(tick_seconds);
    }

    auto next_tick() -> void {
        const uint64 before = world.tick_count();
        while (world.tick_count() == before) {
            tick();
        }
    }

    auto run_for(
        float32 seconds
    ) -> void {
        for (float32 elapsed = 0.0F; elapsed < seconds; elapsed += tick_seconds) {
            tick();
        }
    }

    [[nodiscard]] auto grounded() const -> bool {
        return world.get<ecs::rigid_body_state_component>(player).grounded;
    }

    [[nodiscard]] auto jumps() const -> uint32 {
        return world.get<game::locomotion_component>(player).jump_count;
    }

    [[nodiscard]] auto settle() -> bool {
        const auto& placement = world.system<game::surface_placement_system>();
        testing::wait_until([&] { return !placement.is_waiting(player); }, [&] { tick(); });
        for (float32 waited = 0.0F; waited < 3.0F && !grounded(); waited += tick_seconds) {
            tick();
        }
        run_for(0.1F);
        return grounded();
    }

    auto lift(
        float32 height
    ) -> void {
        auto position = world.get<ecs::transform_component>(player).get_position();
        position.y += height;
        world.edit<ecs::transform_component>(player).set_position(position);
    }

    auto press_jump() -> void {
        world.system<client::local_control_system>().mapper().key(keys::SPACE, true);
        next_tick();
        world.system<client::local_control_system>().mapper().key(keys::SPACE, false);
    }
};

}  // namespace

TEST_CASE(
    "a jump is taken just after walking off the ground, not later", "[game][jump]"
) {
    grounded_world g;
    REQUIRE(g.settle());

    const uint32 before = g.jumps();
    g.lift(drop_height);
    g.next_tick();
    REQUIRE_FALSE(g.grounded());

    g.press_jump();
    REQUIRE(g.jumps() == before + 1);

    REQUIRE(g.settle());
    const uint32 landed = g.jumps();
    g.lift(drop_height * 4.0F);
    g.run_for(0.2F);
    REQUIRE_FALSE(g.grounded());

    g.press_jump();
    g.run_for(0.05F);
    REQUIRE(g.jumps() == landed);
}

TEST_CASE(
    "a jump pressed just before landing is taken on landing", "[game][jump]"
) {
    grounded_world g;
    REQUIRE(g.settle());

    const uint32 before = g.jumps();
    g.lift(drop_height);
    g.run_for(0.16F);
    REQUIRE_FALSE(g.grounded());
    REQUIRE(g.jumps() == before);

    g.press_jump();
    REQUIRE(g.jumps() == before);
    g.run_for(0.2F);
    REQUIRE(g.jumps() == before + 1);
}

TEST_CASE(
    "without a buffer the same early press is lost", "[game][jump]"
) {
    grounded_world g;
    game::fighter_tuning{g.world}.drive().input_buffer_seconds = 0.0F;
    REQUIRE(g.settle());

    const uint32 before = g.jumps();
    g.lift(drop_height);
    g.run_for(0.16F);
    g.press_jump();
    g.run_for(0.2F);
    REQUIRE(g.jumps() == before);
}

TEST_CASE(
    "every pressed jump lifts the body when frames outpace physics", "[game][jump]"
) {
    constexpr float32 fast_tick = 1.0F / 240.0F;
    grounded_world g{fast_tick};
    REQUIRE(g.settle());

    for (int32 attempt = 0; attempt < 6; ++attempt) {
        INFO("attempt " << attempt);
        const float32 floor_y = g.world.get<ecs::transform_component>(g.player).get_position().y;
        const uint32 before   = g.jumps();

        for (int32 offset = 0; offset < attempt; ++offset) {
            g.tick();
        }
        g.press_jump();
        g.run_for(0.15F);

        REQUIRE(g.jumps() == before + 1);
        REQUIRE(g.world.get<ecs::transform_component>(g.player).get_position().y > floor_y + 10.0F);
        REQUIRE(g.settle());
    }
}

TEST_CASE(
    "a jump rises, falls and lands, a drop only falls", "[game][jump]"
) {
    grounded_world g{GENERATE(display_tick_seconds, 1.0F / 240.0F)};
    REQUIRE(g.settle());
    g.run_for(0.3F);

    const game::fighter_view state{g.world, g.player};
    const auto& fsm   = g.world.get<ecs::animation_fsm_component>(g.player);
    const auto phases = [&](float32 seconds) {
        std::vector<std::string> seen{"idle"};
        for (float32 elapsed = 0.0F; elapsed < seconds; elapsed += g.tick_seconds) {
            g.tick();
            const auto& current = fsm.machines[0].get_current_state();
            if (seen.back() != current) {
                seen.push_back(current);
            }
        }
        return seen;
    };

    REQUIRE(state.locomotion().air == game::air_state::ground);
    REQUIRE(fsm.machines[0].get_current_state() == "idle");

    g.press_jump();
    REQUIRE(phases(2.0F) == std::vector<std::string>{"idle", "rise", "fall", "land", "idle"});
    REQUIRE(state.locomotion().air == game::air_state::ground);

    g.lift(static_cast<float32>(units_per_voxel) * 1.5F);
    REQUIRE(phases(2.0F) == std::vector<std::string>{"idle", "fall", "land", "idle"});

    g.lift(drop_height * 8.0F);
    REQUIRE(phases(3.0F) == std::vector<std::string>{"idle", "fall", "land_hard", "idle"});
}

TEST_CASE(
    "a hard landing takes control away until its clip gives it back", "[game][jump]"
) {
    grounded_world g{GENERATE(display_tick_seconds, 1.0F / 240.0F)};
    REQUIRE(g.settle());
    g.run_for(0.3F);

    const game::fighter_view state{g.world, g.player};
    g.lift(drop_height * 8.0F);
    for (int32 tick = 0; tick < 400 && state.locomotion().hard_landings == 0; ++tick) {
        g.tick();
    }
    REQUIRE(state.locomotion().hard_landings == 1);

    g.world.system<client::local_control_system>().mapper().key(keys::W, true);
    float32 locked_for = 0.0F;
    for (float32 elapsed = 0.0F; elapsed < 0.9F; elapsed += g.tick_seconds) {
        g.tick();
        if (state.status().body_locked) {
            locked_for += g.tick_seconds;
            const auto& wish = g.world.get<ecs::movement_intent_component>(g.player).wish_velocity;
            REQUIRE(std::abs(wish.z) < 5.0F);
        }
    }

    REQUIRE(locked_for > 0.5F);
    REQUIRE(locked_for < 0.7F);
    REQUIRE_FALSE(state.status().body_locked);
    const auto& wish = g.world.get<ecs::movement_intent_component>(g.player).wish_velocity;
    REQUIRE(std::abs(wish.z) > 90.0F);
}

TEST_CASE(
    "a landing is soft from a jump or a short drop and hard from a tall one", "[game][jump]"
) {
    grounded_world g{GENERATE(display_tick_seconds, 1.0F / 240.0F)};
    REQUIRE(g.settle());
    g.run_for(0.3F);

    const game::fighter_view state{g.world, g.player};
    const uint32 soft = state.locomotion().soft_landings;
    const uint32 hard = state.locomotion().hard_landings;

    g.press_jump();
    g.run_for(0.1F);
    REQUIRE(g.settle());
    REQUIRE(state.locomotion().soft_landings == soft + 1);
    REQUIRE(state.locomotion().hard_landings == hard);

    g.lift(static_cast<float32>(units_per_voxel) * 1.5F);
    g.run_for(0.15F);
    REQUIRE(g.settle());
    REQUIRE(state.locomotion().soft_landings == soft + 2);

    g.lift(drop_height * 8.0F);
    g.run_for(0.15F);
    REQUIRE(g.settle());
    REQUIRE(state.locomotion().soft_landings == soft + 2);
    REQUIRE(state.locomotion().hard_landings == hard + 1);
}

TEST_CASE(
    "a landing is hard by the height of the fall, not by the speed of it", "[game][jump]"
) {
    grounded_world g;
    REQUIRE(g.settle());
    g.run_for(0.3F);
    const game::fighter_view state{g.world, g.player};
    const game::fighter_tuning tuning{g.world};
    const float32 block = static_cast<float32>(units_per_voxel);

    tuning.air().jump_impulse *= 2.0F;
    const uint32 hard = state.locomotion().hard_landings;
    g.press_jump();
    g.run_for(0.1F);
    REQUIRE(g.settle());
    CHECK(state.locomotion().hard_landings == hard);

    g.lift(block * 1.9F);
    g.run_for(0.15F);
    REQUIRE(g.settle());
    CHECK(state.locomotion().hard_landings == hard);

    g.lift(block * 3.0F);
    g.run_for(0.15F);
    REQUIRE(g.settle());
    CHECK(state.locomotion().hard_landings == hard + 1);
}

TEST_CASE(
    "a jump rises through its takeoff and cannot jump again when frames outpace physics",
    "[game][jump]"
) {
    constexpr float32 fast_tick = 1.0F / 240.0F;
    grounded_world g{fast_tick};
    REQUIRE(g.settle());
    g.run_for(0.3F);

    const auto& fsm     = g.world.get<ecs::animation_fsm_component>(g.player);
    const uint32 before = g.jumps();

    g.press_jump();
    bool rose = false;
    for (float32 elapsed = 0.0F; elapsed < 0.2F; elapsed += fast_tick) {
        g.tick();
        rose = rose || fsm.machines[0].get_current_state() == "rise";
    }
    REQUIRE(rose);

    g.run_for(0.02F);
    g.press_jump();
    g.run_for(0.1F);
    REQUIRE(g.jumps() == before + 1);
}

TEST_CASE(
    "a running jump splits the legs, the swing leg is the one not on the ground", "[game][jump]"
) {
    grounded_world g;
    REQUIRE(g.settle());
    g.run_for(0.3F);

    const game::fighter_view state{g.world, g.player};
    const auto& layers = g.world.get<ecs::animation_player_component>(g.player);

    g.press_jump();
    g.run_for(0.3F);
    REQUIRE(std::abs(state.pose().stride) < 0.05F);
    REQUIRE(g.settle());
    g.run_for(0.5F);

    std::string planted;
    g.world.system<client::local_control_system>().mapper().key(keys::W, true);
    for (float32 elapsed = 0.0F; elapsed < 0.45F; elapsed += g.tick_seconds) {
        g.tick();
        for (const auto& event : g.world.get<ecs::animation_events_component>(g.player).fired) {
            if (event.name == "footstep") {
                planted = event.payload;
            }
        }
    }
    REQUIRE_FALSE(planted.empty());

    g.lift(drop_height * 2.0F);
    float32 widest = 0.0F;
    for (float32 elapsed = 0.0F; elapsed < 0.4F; elapsed += g.tick_seconds) {
        g.tick();
        for (const auto& event : g.world.get<ecs::animation_events_component>(g.player).fired) {
            if (event.name == "footstep") {
                planted = event.payload;
            }
        }
        if (std::abs(state.pose().stride) > std::abs(widest)) {
            widest = state.pose().stride;
        }
    }
    const float32 expected = planted == "left" ? 1.0F : -1.0F;
    REQUIRE(widest * expected > 0.6F);

    g.world.system<client::local_control_system>().mapper().key(keys::W, false);
    REQUIRE(g.settle());
    g.run_for(0.6F);
    REQUIRE(std::abs(state.pose().stride) < 0.05F);
}

TEST_CASE(
    "a roll carries the body two heights and turns it over once", "[game][dodge]"
) {
    grounded_world g;
    REQUIRE(g.settle());
    g.run_for(0.3F);

    const game::fighter_view state{g.world, g.player};
    const game::fighter_tuning tuning{g.world};
    const auto pose   = state.rig().get_pose();
    const vec3f start = g.world.get<ecs::transform_component>(g.player).get_position();
    auto& mapper      = g.world.system<client::local_control_system>().mapper();

    mapper.key(keys::W, true);
    mapper.key(keys::LEFT_CONTROL, true);
    g.next_tick();
    mapper.key(keys::LEFT_CONTROL, false);
    mapper.key(keys::W, false);
    REQUIRE(state.dodge().is_rolling());
    REQUIRE(state.dodge().facing.z < -0.99F);

    float32 most_upside_down = 1.0F;
    float32 highest_centre   = 0.0F;
    float32 lowest_centre    = 1.0e9F;
    for (float32 elapsed = 0.0F; elapsed < tuning.dodge().roll_seconds; elapsed += g.tick_seconds) {
        g.tick();
        const auto& placed = g.world.get<ecs::transform_component>(pose);
        const auto turn    = placed.get_rotation();
        most_upside_down   = std::min(most_upside_down, 1.0F - 2.0F * turn.x * turn.x);

        const float32 cosine = 1.0F - 2.0F * turn.x * turn.x;
        const float32 centre = placed.get_position().y + tuning.dodge().roll_pivot_height * cosine;
        highest_centre       = std::max(highest_centre, centre);
        lowest_centre        = std::min(lowest_centre, centre);
    }
    REQUIRE(most_upside_down < -0.9F);
    REQUIRE(highest_centre > tuning.dodge().roll_pivot_height + 2.0F);
    REQUIRE(lowest_centre < tuning.dodge().roll_pivot_height - 4.0F);

    g.run_for(tuning.dodge().roll_recovery_seconds + 0.05F);
    REQUIRE_FALSE(state.dodge().is_rolling());

    const vec3f end = g.world.get<ecs::transform_component>(g.player).get_position();
    const float32 moved =
        std::sqrt((end.x - start.x) * (end.x - start.x) + (end.z - start.z) * (end.z - start.z));
    REQUIRE(moved > tuning.dodge().roll_distance * 0.85F);
    REQUIRE(moved < tuning.dodge().roll_distance * 1.1F);

    g.run_for(0.3F);
    const auto& rest = g.world.get<ecs::transform_component>(pose);
    REQUIRE(std::abs(rest.get_position().y) < 0.01F);
    REQUIRE(std::abs(rest.get_position().z) < 0.01F);
}

TEST_CASE(
    "the shown roll centre moves smoothly when frames outpace the tick", "[game][dodge]"
) {
    grounded_world g{1.0F / 240.0F};
    REQUIRE(g.settle());
    g.run_for(0.3F);
    const game::fighter_view state{g.world, g.player};
    const game::fighter_tuning tuning{g.world};
    auto& mapper = g.world.system<client::local_control_system>().mapper();
    mapper.key(keys::W, true);
    mapper.key(keys::LEFT_CONTROL, true);
    g.next_tick();
    mapper.key(keys::LEFT_CONTROL, false);
    mapper.key(keys::W, false);
    std::vector<float32> heights;
    std::vector<float32> stepped;
    const vec3f pivot{0.0F, tuning.dodge().roll_pivot_height, 0.0F};
    const ecs::entity pose  = state.rig().get_pose();
    const ecs::entity above = g.world.get<ecs::hierarchy_component>(pose).parent;
    for (int32 tail = 0; tail < 24; tail += state.dodge().is_rolling() ? 0 : 1) {
        g.tick();
        const auto& placed = g.world.get<ecs::transform_component>(pose);
        const auto back    = math::inverse_matrix(ecs::shown_matrix_of(g.world, above));
        REQUIRE(back.has_value());
        heights.push_back((*back * ecs::shown_matrix_of(g.world, pose) * pivot).y);
        stepped.push_back((g.world.get<ecs::world_transform_component>(pose).local * pivot).y);
    }
    const auto sharpest = [](const std::vector<float32>& curve) {
        float32 worst = 0.0F;
        for (std::size_t i = 2; i < curve.size(); ++i) {
            worst = std::max(worst, std::abs(curve[i] - 2.0F * curve[i - 1] + curve[i - 2]));
        }
        return worst;
    };
    REQUIRE(sharpest(stepped) > 0.6F);
    REQUIRE(sharpest(heights) < sharpest(stepped) / 3.0F);
}

TEST_CASE(
    "a roll is invulnerable for the window its clip marks", "[game][dodge]"
) {
    grounded_world g;
    REQUIRE(g.settle());
    g.run_for(0.3F);
    const game::fighter_view state{g.world, g.player};
    const game::fighter_tuning tuning{g.world};
    auto& mapper = g.world.system<client::local_control_system>().mapper();
    REQUIRE_FALSE(state.dodge().invulnerable);

    mapper.key(keys::W, true);
    mapper.key(keys::LEFT_CONTROL, true);
    g.next_tick();
    mapper.key(keys::LEFT_CONTROL, false);
    mapper.key(keys::W, false);
    REQUIRE(state.dodge().is_rolling());

    float32 elapsed        = 0.0F;
    float32 first_iframe   = -1.0F;
    float32 iframe_seconds = 0.0F;
    while (state.dodge().is_rolling()) {
        g.tick();
        elapsed += g.tick_seconds;
        if (state.dodge().invulnerable) {
            first_iframe = first_iframe < 0.0F ? elapsed : first_iframe;
            iframe_seconds += g.tick_seconds;
        }
        REQUIRE(
            elapsed < tuning.dodge().roll_seconds + tuning.dodge().roll_recovery_seconds + 0.1F
        );
    }
    REQUIRE(first_iframe > 0.0F);
    REQUIRE(first_iframe < 0.15F);
    REQUIRE(iframe_seconds > 0.26F);
    REQUIRE(iframe_seconds < 0.34F);
    REQUIRE_FALSE(state.dodge().invulnerable);
}

TEST_CASE(
    "a dash lunges one height without turning over and is invulnerable briefly", "[game][dodge]"
) {
    grounded_world g;
    REQUIRE(g.settle());
    g.run_for(0.3F);
    const game::fighter_view state{g.world, g.player};
    const game::fighter_tuning tuning{g.world};
    auto& mapper         = g.world.system<client::local_control_system>().mapper();
    tuning.dodge().dodge = game::dodge_kind::dash;
    const vec3f start    = g.world.get<ecs::transform_component>(g.player).get_position();

    mapper.key(keys::W, true);
    mapper.key(keys::LEFT_CONTROL, true);
    g.next_tick();
    mapper.key(keys::LEFT_CONTROL, false);
    mapper.key(keys::W, false);
    REQUIRE(state.dodge().is_dashing());
    REQUIRE_FALSE(state.dodge().is_rolling());

    float32 elapsed        = 0.0F;
    float32 iframe_seconds = 0.0F;
    float32 most_tilted    = 1.0F;
    while (state.dodge().is_dodging()) {
        g.tick();
        elapsed += g.tick_seconds;
        iframe_seconds += state.dodge().invulnerable ? g.tick_seconds : 0.0F;
        const auto turn =
            g.world.get<ecs::transform_component>(state.rig().get_pose()).get_rotation();
        most_tilted = std::min(most_tilted, 1.0F - 2.0F * turn.x * turn.x);
        REQUIRE(
            elapsed < tuning.dodge().dash_seconds + tuning.dodge().dash_recovery_seconds + 0.1F
        );
    }
    REQUIRE(most_tilted > 0.9F);
    REQUIRE(iframe_seconds > 0.08F);
    REQUIRE(iframe_seconds < 0.16F);

    const vec3f end = g.world.get<ecs::transform_component>(g.player).get_position();
    const float32 moved =
        std::sqrt((end.x - start.x) * (end.x - start.x) + (end.z - start.z) * (end.z - start.z));
    REQUIRE(moved > tuning.dodge().dash_distance * 0.85F);
    REQUIRE(moved < tuning.dodge().dash_distance * 1.15F);
    REQUIRE(state.stamina().stamina < tuning.stamina().segment);
}

TEST_CASE(
    "a dodge into a thin wall stops at it, neither through nor over it", "[game][dodge]"
) {
    const auto kind          = GENERATE(game::dodge_kind::roll, game::dodge_kind::dash);
    const float32 frame_rate = GENERATE(60.0F, 240.0F);
    INFO("dash " << (kind == game::dodge_kind::dash) << ", frames a second " << frame_rate);
    grounded_world g{1.0F / frame_rate};
    REQUIRE(g.settle());
    g.run_for(0.3F);
    const game::fighter_view state{g.world, g.player};
    const game::fighter_tuning tuning{g.world};
    auto& mapper         = g.world.system<client::local_control_system>().mapper();
    auto& grid           = *g.world.system<ecs::world_grid_system>().grid();
    tuning.dodge().dodge = kind;

    const int32 unit    = grid.world_units_per_voxel();
    const vec3f start   = g.world.get<ecs::transform_component>(g.player).get_position();
    const auto voxel_of = [unit](float32 at) {
        return static_cast<int32>(std::floor(at / static_cast<float32>(unit)));
    };
    const int32 wall_z = voxel_of(start.z - 24.0F);
    const int32 feet_y = voxel_of(start.y);
    const int32 top_y  = feet_y + 8;
    for (int32 x = voxel_of(start.x) - 4; x <= voxel_of(start.x) + 4; ++x) {
        for (int32 y = feet_y - 3; y <= top_y; ++y) {
            grid.set_voxel(vec3i{x, y, wall_z} * unit, color_ids::gray[14]);
        }
    }

    mapper.key(keys::W, true);
    mapper.key(keys::LEFT_CONTROL, true);
    g.next_tick();
    mapper.key(keys::LEFT_CONTROL, false);
    mapper.key(keys::W, false);
    REQUIRE(state.dodge().is_dodging());
    while (state.dodge().is_dodging()) {
        g.tick();
    }
    g.run_for(0.2F);

    const vec3f end              = g.world.get<ecs::transform_component>(g.player).get_position();
    const float32 wall_near_face = static_cast<float32>((wall_z + 1) * unit);
    REQUIRE(end.z > wall_near_face);
    REQUIRE(end.z < wall_near_face + 12.0F);
    REQUIRE(end.y < static_cast<float32>(top_y * unit));
}

TEST_CASE(
    "a dodge spends a whole segment of stamina and waits for it to fill again", "[game][dodge]"
) {
    grounded_world g;
    REQUIRE(g.settle());
    g.run_for(0.3F);
    const game::fighter_view state{g.world, g.player};
    const game::fighter_tuning tuning{g.world};
    auto& mapper           = g.world.system<client::local_control_system>().mapper();
    const auto press_dodge = [&] {
        mapper.key(keys::LEFT_CONTROL, true);
        g.next_tick();
        mapper.key(keys::LEFT_CONTROL, false);
    };

    const float32 segment = tuning.stamina().segment;
    REQUIRE(state.stamina().stamina == tuning.stamina().most());
    mapper.key(keys::W, true);
    press_dodge();
    mapper.key(keys::W, false);
    REQUIRE(state.dodge().count == 1);
    REQUIRE(state.stamina().stamina == tuning.stamina().most() - segment);
    REQUIRE(state.stamina().rest_left > 0.0F);
    while (state.dodge().is_rolling()) {
        g.tick();
    }

    press_dodge();
    g.run_for(0.5F);
    REQUIRE(state.dodge().count == 1);
    REQUIRE_FALSE(state.dodge().is_rolling());
    REQUIRE(state.stamina().stamina > 0.0F);
    REQUIRE(state.stamina().stamina < segment);

    g.run_for(0.4F);
    REQUIRE(state.stamina().stamina == segment);
    press_dodge();
    REQUIRE(state.dodge().count == 2);
    REQUIRE(state.dodge().is_rolling());
}

TEST_CASE(
    "a dodge pressed just before the segment fills is taken when it does", "[game][dodge]"
) {
    grounded_world g;
    REQUIRE(g.settle());
    g.run_for(0.3F);
    const game::fighter_view state{g.world, g.player};
    const game::fighter_tuning tuning{g.world};
    auto& mapper = g.world.system<client::local_control_system>().mapper();

    mapper.key(keys::W, true);
    mapper.key(keys::LEFT_CONTROL, true);
    g.next_tick();
    mapper.key(keys::LEFT_CONTROL, false);
    mapper.key(keys::W, false);
    while (state.dodge().is_rolling()) {
        g.tick();
    }
    const auto& stamina = tuning.stamina();
    while ((stamina.segment - state.stamina().stamina) / stamina.regen >
           tuning.drive().input_buffer_seconds * 0.5F) {
        g.tick();
    }

    mapper.key(keys::LEFT_CONTROL, true);
    g.next_tick();
    mapper.key(keys::LEFT_CONTROL, false);
    REQUIRE(state.dodge().count == 1);
    g.run_for(tuning.drive().input_buffer_seconds);
    REQUIRE(state.dodge().count == 2);
}

TEST_CASE(
    "two segments of stamina give two dodges in a row", "[game][dodge]"
) {
    grounded_world g;
    REQUIRE(g.settle());
    const game::fighter_view state{g.world, g.player};
    const game::fighter_tuning tuning{g.world};
    auto& mapper              = g.world.system<client::local_control_system>().mapper();
    tuning.stamina().segments = 2;
    g.run_for(0.3F + (tuning.stamina().segment / tuning.stamina().regen));
    REQUIRE(state.stamina().stamina == tuning.stamina().most());

    for (const uint32 count : {1U, 2U}) {
        mapper.key(keys::LEFT_CONTROL, true);
        g.next_tick();
        mapper.key(keys::LEFT_CONTROL, false);
        REQUIRE(state.dodge().count == count);
        while (state.dodge().is_rolling()) {
            g.tick();
        }
    }
    CHECK(state.stamina().stamina < tuning.stamina().segment);
}

TEST_CASE(
    "holding jump does not hop again", "[game][jump]"
) {
    grounded_world g;
    REQUIRE(g.settle());

    const uint32 before = g.jumps();
    g.world.system<client::local_control_system>().mapper().key(keys::SPACE, true);
    g.run_for(2.0F);
    REQUIRE(g.jumps() == before + 1);
}

namespace {

struct guard_stand {
    grounded_world g;
    const game::fighter_view state{g.world, g.player};
    client::input_mapper& mapper = g.world.system<client::local_control_system>().mapper();

    explicit guard_stand(
        float32 tick = display_tick_seconds
    )
        : g{tick} {
        static_cast<void>(g.settle());
        g.world.system<game::fighter_system>().arm(g.player, game::loadout::melee);
        g.tick();
        g.run_for(0.3F);
    }

    [[nodiscard]] auto action_state() const -> const std::string& {
        return g.world.get<ecs::animation_fsm_component>(g.player).machines[1].get_current_state();
    }

    [[nodiscard]] auto look() const -> vec3f {
        return g.world.get<game::control_component>(g.player).frame.look_forward_flat();
    }

    [[nodiscard]] auto faces_the_look() const -> bool {
        const auto rotation = g.world.get<ecs::transform_component>(g.player).get_rotation();
        return std::abs(math::dot(rotation, math::quat_look_y(look()))) > 0.999F;
    }

    [[nodiscard]] auto planar_speed() const -> float32 {
        const auto wish = g.world.get<ecs::movement_intent_component>(g.player).wish_velocity;
        return std::sqrt(wish.x * wish.x + wish.z * wish.z);
    }
};

}  // namespace

TEST_CASE(
    "the shield comes with the sword and is raised while the block is held", "[game][guard]"
) {
    guard_stand s;
    REQUIRE(s.g.grounded());
    REQUIRE(s.state.hands().has_weapon());
    REQUIRE(s.state.hands().has_shield());
    REQUIRE_FALSE(s.state.shield().guarding);

    s.mapper.button(mouse::buttons::RIGHT, true);
    s.g.run_for(0.2F);
    REQUIRE(s.state.shield().guarding);
    REQUIRE(s.action_state() == "block");

    s.mapper.button(mouse::buttons::RIGHT, false);
    s.g.run_for(0.3F);
    REQUIRE_FALSE(s.state.shield().guarding);
    REQUIRE(s.action_state() == "none");
}

TEST_CASE(
    "in the guard the body faces the look and walks slower aside than ahead", "[game][guard]"
) {
    guard_stand s;
    const game::fighter_tuning tuning{s.g.world};
    const float32 run_speed = s.g.world.system<game::body_drive_system>().tuning().run_speed;

    s.mapper.cursor_at(0.0, 0.0);
    s.g.tick();
    const vec3f look_before = s.look();
    s.mapper.cursor_at(900.0, 0.0);
    s.g.run_for(0.05F);
    REQUIRE(math::dot(look_before, s.look()) < 0.5F);
    REQUIRE_FALSE(s.faces_the_look());

    s.mapper.button(mouse::buttons::RIGHT, true);
    s.g.run_for(0.6F);
    REQUIRE(s.faces_the_look());

    s.mapper.key(keys::D, true);
    s.g.run_for(0.6F);
    REQUIRE(
        s.planar_speed() ==
        Catch::Approx(run_speed * tuning.drive().guard_side_speed_scale).epsilon(0.02)
    );
    s.mapper.key(keys::D, false);

    s.mapper.key(keys::W, true);
    s.g.run_for(0.6F);
    REQUIRE(
        s.planar_speed() ==
        Catch::Approx(run_speed * tuning.drive().guard_speed_scale).epsilon(0.02)
    );
    REQUIRE(s.faces_the_look());
}

TEST_CASE(
    "the run clip keeps pace with how fast the body runs", "[game][jump]"
) {
    guard_stand s;
    const game::fighter_tuning tuning{s.g.world};
    const auto& layers = s.g.world.get<ecs::animation_player_component>(s.g.player);
    const auto& fsm    = s.g.world.get<ecs::animation_fsm_component>(s.g.player);

    s.mapper.key(keys::W, true);
    s.g.run_for(0.6F);
    REQUIRE(fsm.machines[0].get_current_state() == "run");
    CHECK(
        layers.layer(0).playback_speed ==
        Catch::Approx(s.planar_speed() / tuning.pose().run_step_speed).epsilon(0.02)
    );
    CHECK(layers.layer(0).playback_speed == Catch::Approx(1.0F).epsilon(0.02));

    tuning.pose().run_step_speed = 50.0F;
    s.g.run_for(0.1F);
    CHECK(layers.layer(0).playback_speed == Catch::Approx(2.0F).epsilon(0.02));
    s.mapper.key(keys::W, false);
}

TEST_CASE(
    "the stance steps pick a clip by the side the body moves to", "[game][guard]"
) {
    guard_stand s;
    const game::fighter_tuning tuning{s.g.world};
    const auto& layers          = s.g.world.get<ecs::animation_player_component>(s.g.player);
    const auto locomotion_state = [&] {
        return s.g.world.get<ecs::animation_fsm_component>(s.g.player)
            .machines[0]
            .get_current_state();
    };

    s.mapper.button(mouse::buttons::RIGHT, true);
    s.g.run_for(0.3F);
    REQUIRE(locomotion_state() == "stance_idle");

    s.mapper.key(keys::S, true);
    s.g.run_for(0.6F);
    REQUIRE(locomotion_state() == "walk_b");
    REQUIRE(
        layers.layer(0).playback_speed ==
        Catch::Approx(s.planar_speed() / tuning.pose().stance_step_speed).epsilon(0.02)
    );
    s.mapper.key(keys::S, false);

    s.mapper.key(keys::D, true);
    s.g.run_for(0.6F);
    REQUIRE(locomotion_state() == "walk_r");
    REQUIRE(layers.layer(0).playback_speed > s.planar_speed() / tuning.pose().stance_step_speed);

    s.mapper.key(keys::A, true);
    s.mapper.key(keys::D, false);
    s.g.run_for(0.6F);
    REQUIRE(locomotion_state() == "walk_l");

    s.mapper.key(keys::A, false);
    s.mapper.button(mouse::buttons::RIGHT, false);
    s.g.run_for(0.3F);
    REQUIRE_FALSE(locomotion_state().starts_with("walk_"));
}

TEST_CASE(
    "a hit on the shield plays the recoil only while guarding", "[game][guard]"
) {
    guard_stand s;
    auto& combat        = s.g.world.system<game::combat_system>();
    auto recipe         = game::skeleton_recipe;
    recipe.body         = "p_humanoid";
    recipe.arms         = game::loadout::unarmed;
    const auto skeleton = s.g.world.system<game::fighter_system>().spawn(recipe);
    s.g.world.modify(skeleton).without<game::brain_component>();
    const vec3f at = s.g.world.get<ecs::transform_component>(s.g.player).get_position();
    s.g.world.edit<ecs::transform_component>(skeleton).set_position(at + s.look() * 60.0F);

    REQUIRE(
        combat.land({.attacker = skeleton, .target = s.g.player}).result !=
        game::blow_result::blocked
    );
    s.g.next_tick();
    s.g.next_tick();
    REQUIRE(s.state.shield().blocked_hits == 0);

    s.mapper.button(mouse::buttons::RIGHT, true);
    s.g.run_for(0.4F);
    REQUIRE(
        combat.land({.attacker = skeleton, .target = s.g.player}).result ==
        game::blow_result::blocked
    );
    s.g.next_tick();
    s.g.next_tick();
    REQUIRE(s.action_state() == "block_impact");
    REQUIRE(s.state.shield().blocked_hits == 1);

    const auto& hands = s.g.world.get<ecs::animation_player_component>(s.g.player).layer(1);
    float32 faintest  = 1.0F;
    for (int32 frame = 0; frame < 60; ++frame) {
        s.g.tick();
        faintest = std::min(faintest, hands.fade_influence);
    }
    REQUIRE(s.action_state() == "block");
    REQUIRE(faintest > 0.9F);
}

TEST_CASE(
    "standing in the stance the feet hold the ground and step after a wide turn", "[game][guard]"
) {
    guard_stand s;
    const game::fighter_tuning tuning{s.g.world};

    s.mapper.cursor_at(0.0, 0.0);
    s.mapper.button(mouse::buttons::RIGHT, true);
    s.g.run_for(1.0F);
    s.mapper.button(mouse::buttons::RIGHT, false);
    s.g.run_for(1.0F);
    s.mapper.button(mouse::buttons::RIGHT, true);
    s.g.run_for(0.3F);
    const uint32 steps_before = s.state.pose().turn_steps;

    s.mapper.cursor_at(300.0, 0.0);
    s.g.run_for(0.3F);
    REQUIRE(s.state.pose().turn_steps == steps_before);
    REQUIRE(std::abs(s.state.pose().foot_twist_degrees(0)) == Catch::Approx(30.0F).margin(2.0F));
    REQUIRE(std::abs(s.state.pose().foot_twist_degrees(1)) == Catch::Approx(30.0F).margin(2.0F));

    s.mapper.cursor_at(900.0, 0.0);
    s.g.run_for(1.0F);
    REQUIRE(s.state.pose().turn_steps >= steps_before + 2);
    for (const std::size_t foot : {std::size_t{0}, std::size_t{1}}) {
        REQUIRE_FALSE(s.state.pose().is_foot_stepping(foot));
        REQUIRE(
            std::abs(s.state.pose().foot_twist_degrees(foot)) <
            tuning.pose().stance_turn_step_degrees
        );
    }

    s.mapper.button(mouse::buttons::RIGHT, false);
    s.g.run_for(1.0F);
    REQUIRE(std::abs(s.state.pose().foot_twist_degrees(0)) < 1.0F);
    REQUIRE(std::abs(s.state.pose().foot_twist_degrees(1)) < 1.0F);
}

TEST_CASE(
    "the feet stay under the body however long the stance turns in place", "[game][guard]"
) {
    const float32 tick = GENERATE(display_tick_seconds, 0.004F);
    guard_stand s{tick};
    const auto foot_reach = [&] {
        float32 farthest = 0.0F;
        for (const auto* part : {"foot_left", "foot_right"}) {
            s.g.world.for_each<ecs::animation_target_component>(
                [&](ecs::entity ent, const ecs::animation_target_component& target) {
                    if (target.name == part) {
                        const vec3f at =
                            s.g.world.get<ecs::transform_component>(ent).get_position();
                        REQUIRE(std::isfinite(at.x));
                        REQUIRE(std::isfinite(at.z));
                        farthest = std::max(farthest, std::sqrt(at.x * at.x + at.z * at.z));
                    }
                }
            );
        }
        return farthest;
    };

    s.mapper.button(mouse::buttons::RIGHT, true);
    float64 cursor    = 0.0;
    float32 farthest  = 0.0F;
    const int32 ticks = static_cast<int32>(6.4F / tick);
    for (int32 tick_index = 0; tick_index < ticks; ++tick_index) {
        cursor += (tick_index * tick) - std::floor(tick_index * tick / 1.92F) * 1.92F < 0.96F ?
            1560.0 * tick :
            -750.0 * tick;
        s.mapper.cursor_at(cursor, 0.0);
        s.g.tick();
        farthest = std::max(farthest, foot_reach());
    }
    REQUIRE(farthest < 12.0F);
}

TEST_CASE(
    "a strike leaves the guard at once, goes where the body looks and the guard comes back",
    "[game][guard]"
) {
    guard_stand s;
    const auto& layers = s.g.world.get<ecs::animation_player_component>(s.g.player);

    s.mapper.cursor_at(0.0, 0.0);
    s.mapper.button(mouse::buttons::RIGHT, true);
    s.g.run_for(0.6F);
    REQUIRE(s.state.shield().guarding);

    s.mapper.key(keys::D, true);
    s.g.run_for(0.3F);
    s.mapper.button(mouse::buttons::LEFT, true);
    s.g.next_tick();
    s.mapper.button(mouse::buttons::LEFT, false);

    REQUIRE(s.state.sword().is_swinging());
    REQUIRE_FALSE(s.state.shield().guarding);
    REQUIRE(s.state.locomotion().in_stance);
    REQUIRE(s.action_state() == "attack_1");
    REQUIRE(math::dot(s.state.sword().attack_facing, s.look()) > 0.99F);
    REQUIRE(layers.layer(1).fade_influence > 0.99F);
    s.mapper.key(keys::D, false);

    for (int32 tick_index = 0; tick_index < 200 && s.state.sword().is_swinging(); ++tick_index) {
        s.g.tick();
        REQUIRE(s.state.locomotion().in_stance);
    }
    s.g.tick();
    REQUIRE(s.state.shield().guarding);
    s.g.run_for(0.2F);
    REQUIRE(s.action_state() == "block");
}

namespace {

struct stair_run {
    float32 pace_on_the_flat   = 0.0F;
    float32 slowest_on_stairs  = std::numeric_limits<float32>::max();
    float32 longest_in_the_air = 0.0F;
    float32 biggest_jolt       = 0.0F;
    float32 risen              = 0.0F;
    bool grounded_at_the_end   = false;
};

auto run_up_stairs(
    bool across_the_corner
) -> stair_run {
    constexpr int32 stairs_at = 8;
    constexpr int32 steps     = 6;

    grounded_world g{display_tick_seconds, game_units_per_voxel};
    const int32 units_per_voxel = g.units;
    REQUIRE(g.settle());

    auto& mapper = g.world.system<client::local_control_system>().mapper();
    mapper.cursor_at(0.0, 0.0);
    g.tick();

    const vec3f look   = g.world.get<game::control_component>(g.player).frame.look_forward_flat();
    const bool along_x = std::abs(look.x) > std::abs(look.z);
    const int32 ahead  = (along_x ? look.x : look.z) > 0.0F ? 1 : -1;

    const vec3f start   = g.world.get<ecs::transform_component>(g.player).get_position();
    const auto vs       = static_cast<float32>(units_per_voxel);
    const int32 floor_y = static_cast<int32>(std::lround((start.y - 0.5F) / vs)) - 1;
    const vec3i origin{
        static_cast<int32>(std::floor(start.x / vs)),
        floor_y,
        static_cast<int32>(std::floor(start.z / vs))
    };

    auto& grid = *g.world.system<ecs::world_grid_system>().grid();
    for (int32 along = -3; along <= stairs_at + steps + 14; ++along) {
        for (int32 aside = -(stairs_at + steps + 14); aside <= stairs_at + steps + 14; ++aside) {
            const int32 by_run  = along - stairs_at + 1;
            const int32 by_side = std::abs(aside) - stairs_at + 1;
            const int32 height =
                std::clamp(across_the_corner ? std::max(by_run, by_side) : by_run, 0, steps);

            for (int32 up = 0; up <= steps + 8; ++up) {
                const vec3i offset =
                    along_x ? vec3i{along * ahead, up, aside} : vec3i{aside, up, along * ahead};
                grid.set_voxel(
                    (origin + offset) * units_per_voxel,
                    up <= height ? color_ids::red[6] : color_ids::air
                );
            }
        }
    }
    g.run_for(0.3F);
    REQUIRE(g.grounded());

    const auto& body                  = g.world.get<ecs::rigid_body_component>(g.player);
    constexpr int32 pace_window_ticks = 12;

    vec3f stood_at   = g.world.get<ecs::transform_component>(g.player).get_position();
    const auto speed = [&] {
        const vec3f now = g.world.get<ecs::transform_component>(g.player).get_position();
        const vec3f gone{now.x - stood_at.x, 0.0F, now.z - stood_at.z};
        stood_at = now;
        return math::length(gone) / (g.tick_seconds * static_cast<float32>(pace_window_ticks));
    };
    const auto risen = [&] {
        return g.world.get<ecs::transform_component>(g.player).get_position().y - start.y;
    };
    const auto shown_height = [&] { return ecs::shown_position_of(g.world, g.player).y - start.y; };

    stair_run seen;

    int32 ticks_in_the_window = 0;

    float32 in_the_air   = 0.0F;
    float32 shown_before = shown_height();

    mapper.key(keys::W, true);
    if (across_the_corner) {
        mapper.key(keys::D, true);
    }
    const float32 run_seconds = 1.8F * vs / 8.0F;
    for (float32 elapsed = 0.0F; elapsed < run_seconds; elapsed += g.tick_seconds) {
        g.tick();

        in_the_air              = g.grounded() ? 0.0F : in_the_air + g.tick_seconds;
        seen.longest_in_the_air = std::max(seen.longest_in_the_air, in_the_air);

        const float32 shown = shown_height();
        seen.biggest_jolt   = std::max(seen.biggest_jolt, std::abs(shown - shown_before));
        shown_before        = shown;

        if (++ticks_in_the_window < pace_window_ticks) {
            continue;
        }
        ticks_in_the_window = 0;

        const float32 pace = speed();
        if (risen() < 0.25F * vs) {
            seen.pace_on_the_flat = pace;
        } else if (risen() < (static_cast<float32>(steps) - 0.5F) * vs) {
            seen.slowest_on_stairs = std::min(seen.slowest_on_stairs, pace);
        }
    }
    mapper.key(keys::W, false);
    mapper.key(keys::D, false);
    g.run_for(0.5F);

    seen.risen               = risen() / vs;
    seen.grounded_at_the_end = g.grounded();
    return seen;
}

}  // namespace

TEST_CASE(
    "between physics steps a running body is shown moving, though it stands still",
    "[game][physics]"
) {
    constexpr float32 fast_tick = 1.0F / 240.0F;

    grounded_world g{fast_tick};
    REQUIRE(g.settle());

    auto& mapper = g.world.system<client::local_control_system>().mapper();
    mapper.cursor_at(0.0, 0.0);
    mapper.key(keys::W, true);
    g.run_for(0.5F);

    int32 frames_the_body_stood  = 0;
    int32 frames_the_shown_stood = 0;
    float32 longest_shown_stride = 0.0F;
    float32 farthest_behind      = 0.0F;

    vec3f body_before  = g.world.get<ecs::transform_component>(g.player).get_position();
    vec3f shown_before = ecs::shown_position_of(g.world, g.player);
    for (int32 frame = 0; frame < 240; ++frame) {
        g.tick();

        const vec3f body  = g.world.get<ecs::transform_component>(g.player).get_position();
        const vec3f shown = ecs::shown_position_of(g.world, g.player);

        frames_the_body_stood += body == body_before ? 1 : 0;
        frames_the_shown_stood += shown == shown_before ? 1 : 0;
        longest_shown_stride = std::max(longest_shown_stride, math::length(shown - shown_before));
        farthest_behind      = std::max(farthest_behind, math::length(body - shown));

        body_before  = body;
        shown_before = shown;
    }
    mapper.key(keys::W, false);

    const float32 run_speed      = g.world.system<game::body_drive_system>().tuning().run_speed;
    const float32 physics_stride = run_speed / 60.0F;

    REQUIRE(frames_the_body_stood > 150);
    REQUIRE(frames_the_shown_stood < 10);
    REQUIRE(longest_shown_stride < physics_stride * 0.6F);
    REQUIRE(farthest_behind <= physics_stride * 1.01F);
}

namespace {

struct zigzag_report {
    float32 fastest_rise = 0.0F;
    float32 fastest_sink = 0.0F;
    int32 false_rises    = 0;
    float32 risen        = 0.0F;
};

enum class bump_way : uint8 {
    straight,
    diagonal,
    sideways,
    flicked,
    let_go,
};

struct bump_approach {
    int32 rise   = 1;
    int32 edge   = 2;
    bool corner  = false;
    bump_way way = bump_way::straight;
};

auto ride_over_bump(
    const bump_approach& approach
) -> zigzag_report {
    constexpr int32 reach         = 7;
    constexpr float32 run_seconds = 0.5F;

    grounded_world g{display_tick_seconds, game_units_per_voxel};
    const int32 units_per_voxel = g.units;
    REQUIRE(g.settle());

    auto& mapper = g.world.system<client::local_control_system>().mapper();
    mapper.cursor_at(0.0, 0.0);
    g.tick();

    const vec3f start   = g.world.get<ecs::transform_component>(g.player).get_position();
    const auto vs       = static_cast<float32>(units_per_voxel);
    const int32 floor_y = static_cast<int32>(std::lround((start.y - 0.5F) / vs)) - 1;
    const vec3i origin{
        static_cast<int32>(std::floor(start.x / vs)),
        floor_y,
        static_cast<int32>(std::floor(start.z / vs))
    };

    const auto beyond = [&](int32 along) { return std::abs(along) >= approach.edge ? 1 : 0; };
    auto& grid        = *g.world.system<ecs::world_grid_system>().grid();
    for (int32 x = -reach; x <= reach; ++x) {
        for (int32 z = -reach; z <= reach; ++z) {
            const int32 steps =
                approach.corner ? beyond(x) + beyond(z) : std::max(beyond(x), beyond(z));
            const int32 height = approach.rise * steps;
            for (int32 up = -3; up <= 3; ++up) {
                grid.set_voxel(
                    (origin + vec3i{x, up, z}) * units_per_voxel,
                    up <= height ? color_ids::red[6] : color_ids::air
                );
            }
        }
    }
    g.tick();

    zigzag_report report;
    float32 height_before = g.world.get<ecs::transform_component>(g.player).get_position().y;
    bool grounded_before  = g.grounded();

    const auto& collider = *ecs::body_box_of(g.world, g.player);
    const vec3f half     = collider.size * 0.5F;
    const auto solid     = [&](int32 vx, int32 vy, int32 vz) {
        return !grid.get_color(vec3i{vx, vy, vz} * units_per_voxel).is_empty();
    };
    const auto stood_on = [&](const vec3f& at) {
        const float32 feet = at.y + collider.position.y - half.y;
        return physics::footing_under(
                   solid, vs, {.x = at.x, .z = at.z, .half_x = half.x, .half_z = half.z}, feet, vs
        )
            .stand;
    };
    const float32 lifted  = 0.15F * vs;
    const float32 settled = 0.02F * vs;
    float32 ground_before = 0.0F;
    bool rising           = false;

    mapper.key(keys::W, approach.way != bump_way::sideways);
    mapper.key(keys::D, approach.way == bump_way::diagonal || approach.way == bump_way::sideways);

    bool changed = false;
    for (float32 elapsed = 0.0F; elapsed < run_seconds; elapsed += g.tick_seconds) {
        const float32 up_now =
            g.world.get<ecs::transform_component>(g.player).get_position().y - start.y;
        if (!changed && approach.way == bump_way::flicked && elapsed >= 0.15F) {
            changed = true;
            mapper.cursor_at(140.0, 0.0);
        }
        if (!changed && approach.way == bump_way::let_go && up_now > 0.3F * vs) {
            changed = true;
            mapper.key(keys::W, false);
        }
        g.tick();

        const auto& body = g.world.get<ecs::rigid_body_state_component>(g.player);

        const float32 height = g.world.get<ecs::transform_component>(g.player).get_position().y;
        if (grounded_before && body.grounded) {
            report.fastest_rise = std::max(report.fastest_rise, height - height_before);
            report.fastest_sink = std::max(report.fastest_sink, height_before - height);
        }
        height_before = height;

        const vec3f placed  = g.world.get<ecs::transform_component>(g.player).get_position();
        const float32 under = stood_on(placed);
        const float32 lift  = (placed.y + collider.position.y - half.y) - under;
        if (!body.grounded) {
            rising = false;
        } else if (!rising && lift < settled) {
            ground_before = under;
        } else if (!rising && lift > lifted) {
            rising = true;
        } else if (rising && lift < settled) {
            rising = false;
            report.false_rises += under == ground_before ? 1 : 0;
            ground_before = under;
        }
        grounded_before = body.grounded;
    }
    mapper.key(keys::W, false);
    mapper.key(keys::D, false);

    report.risen =
        (g.world.get<ecs::transform_component>(g.player).get_position().y - start.y) / vs;
    return report;
}

}  // namespace

TEST_CASE(
    "the body never moves up or down faster than it may", "[game][walker]"
) {
    struct bump_case {
        bump_approach approach;
        float32 risen;
    };
    const auto [approach, risen] = GENERATE(
        bump_case{{.rise = 1, .way = bump_way::straight}, 1.0F},
        bump_case{{.rise = 1, .way = bump_way::diagonal}, 1.0F},
        bump_case{{.rise = 1, .way = bump_way::sideways}, 1.0F},
        bump_case{{.rise = 1, .way = bump_way::flicked}, 1.0F},
        bump_case{{.rise = -1, .way = bump_way::straight}, -1.0F},
        bump_case{{.rise = -1, .way = bump_way::sideways}, -1.0F},
        bump_case{{.rise = -1, .way = bump_way::flicked}, -1.0F},
        bump_case{{.rise = 1, .edge = 1, .corner = true, .way = bump_way::diagonal}, 2.0F},
        bump_case{{.rise = 1, .edge = 1, .corner = true, .way = bump_way::let_go}, 0.0F}
    );
    INFO(
        "rise " << approach.rise << ", edge " << approach.edge << ", corner " << approach.corner
                << ", way " << static_cast<int32>(approach.way)
    );

    constexpr float32 steps_in_a_tick = 2.0F;
    const game::air_tuning tuning{};
    const float32 one_rise = tuning.ride_rise_speed * ecs::physics_system::fixed_dt;
    const float32 one_sink = tuning.ride_sink_speed * ecs::physics_system::fixed_dt;

    const zigzag_report seen = ride_over_bump(approach);

    REQUIRE(seen.risen == Catch::Approx(risen).margin(0.1F));
    REQUIRE(seen.fastest_rise <= (one_rise * steps_in_a_tick) + 0.05F);
    REQUIRE(seen.fastest_sink <= (one_sink * steps_in_a_tick) + 0.05F);
    if (approach.corner && approach.way == bump_way::diagonal) {
        REQUIRE(seen.fastest_rise >= one_rise * 0.99F);
    }
    if (approach.way == bump_way::let_go) {
        REQUIRE(seen.fastest_sink >= one_sink * 0.99F);
    }
    WARN(seen.false_rises << " rises that led nowhere");
}

TEST_CASE(
    "the body walks up stairs as up a ramp", "[game][walker]"
) {
    const bool across_the_corner = GENERATE(false, true);
    const stair_run seen         = run_up_stairs(across_the_corner);
    const auto voxel_size        = static_cast<float32>(game_units_per_voxel);

    REQUIRE(seen.grounded_at_the_end);
    REQUIRE(seen.risen >= 5.9F);
    REQUIRE(seen.pace_on_the_flat > 0.0F);
    REQUIRE(seen.slowest_on_stairs >= seen.pace_on_the_flat * 0.8F);
    REQUIRE(seen.longest_in_the_air == 0.0F);
    REQUIRE(seen.biggest_jolt < 0.6F * voxel_size);
}

namespace {

struct riding_track {
    grounded_world g{display_tick_seconds, game_units_per_voxel};
    float32 voxel_size = static_cast<float32>(game_units_per_voxel);
    vec3f start{};
    vec3i origin{};
    bool along_x = false;
    int32 ahead  = 1;

    explicit riding_track(
        const std::function<int32(int32)>& height_at
    ) {
        REQUIRE(g.settle());

        mapper().cursor_at(0.0, 0.0);
        g.tick();

        const vec3f look = g.world.get<game::control_component>(g.player).frame.look_forward_flat();
        along_x          = std::abs(look.x) > std::abs(look.z);
        ahead            = (along_x ? look.x : look.z) > 0.0F ? 1 : -1;

        start  = at();
        origin = {
            static_cast<int32>(std::floor(start.x / voxel_size)),
            static_cast<int32>(std::lround((start.y - 0.5F) / voxel_size)) - 1,
            static_cast<int32>(std::floor(start.z / voxel_size))
        };

        auto& grid = *g.world.system<ecs::world_grid_system>().grid();
        for (int32 along = -3; along <= 40; ++along) {
            for (int32 aside = -3; aside <= 3; ++aside) {
                for (int32 up = -10; up <= 10; ++up) {
                    const vec3i offset =
                        along_x ? vec3i{along * ahead, up, aside} : vec3i{aside, up, along * ahead};
                    grid.set_voxel(
                        (origin + offset) * game_units_per_voxel,
                        up <= height_at(along) ? color_ids::red[6] : color_ids::air
                    );
                }
            }
        }
        g.run_for(0.3F);
        REQUIRE(g.grounded());
    }

    [[nodiscard]] auto mapper() -> client::input_mapper& {
        return g.world.system<client::local_control_system>().mapper();
    }

    [[nodiscard]] auto at() const -> vec3f {
        return g.world.get<ecs::transform_component>(g.player).get_position();
    }

    [[nodiscard]] auto risen() const -> float32 {
        return (at().y - start.y) / voxel_size;
    }

    [[nodiscard]] auto gone() const -> float32 {
        const vec3f now = at();
        return static_cast<float32>(ahead) * (along_x ? now.x - start.x : now.z - start.z) /
            voxel_size;
    }
};

}  // namespace

TEST_CASE(
    "the body goes down a step without leaving the ground", "[game][walker]"
) {
    riding_track track{[](int32 along) { return along >= 4 ? -1 : 0; }};

    float32 lowest_step = 0.0F;
    float32 before      = track.at().y;
    bool over_the_edge  = false;
    track.mapper().key(keys::W, true);
    for (int32 tick = 0; tick < 90; ++tick) {
        track.g.tick();
        REQUIRE(track.g.grounded());
        lowest_step = std::min(lowest_step, track.at().y - before);
        before      = track.at().y;

        over_the_edge = over_the_edge || track.gone() > 4.0F - (5.9F / track.voxel_size);
        if (!over_the_edge) {
            REQUIRE(track.risen() == Catch::Approx(0.0F).margin(0.01F));
        }
    }

    REQUIRE(track.risen() == Catch::Approx(-1.0F).margin(0.02F));
    REQUIRE(lowest_step > -0.45F * track.voxel_size);
}

TEST_CASE(
    "the body walks off a cliff, falls and lands", "[game][walker]"
) {
    riding_track track{[](int32 along) { return along >= 4 ? -6 : 0; }};

    bool fell = false;
    track.mapper().key(keys::W, true);
    for (int32 tick = 0; tick < 200; ++tick) {
        track.g.tick();
        fell = fell || !track.g.grounded();
        if (!fell) {
            REQUIRE(track.risen() == Catch::Approx(0.0F).margin(0.01F));
        }
    }

    REQUIRE(fell);
    REQUIRE(track.g.grounded());
    REQUIRE(track.risen() == Catch::Approx(-6.0F).margin(0.02F));
}

TEST_CASE(
    "the body is stopped by a wall of two voxels", "[game][walker]"
) {
    constexpr int32 wall_at = 4;
    riding_track track{[](int32 along) { return along >= wall_at ? 2 : 0; }};

    track.mapper().key(keys::W, true);
    track.g.run_for(2.0F);

    REQUIRE(track.g.grounded());
    REQUIRE(track.risen() == Catch::Approx(0.0F).margin(0.02F));
    REQUIRE(track.gone() < static_cast<float32>(wall_at));
}

TEST_CASE(
    "the body jumps onto a ledge of two voxels", "[game][walker]"
) {
    constexpr int32 wall_at = 3;
    riding_track track{[](int32 along) { return along >= wall_at ? 2 : 0; }};

    track.mapper().key(keys::W, true);
    track.g.run_for(0.15F);
    track.g.press_jump();
    track.g.run_for(1.5F);

    REQUIRE(track.g.grounded());
    REQUIRE(track.risen() == Catch::Approx(2.0F).margin(0.02F));
    REQUIRE(track.gone() > static_cast<float32>(wall_at));
}

TEST_CASE(
    "the body rises in front of a step, never inside it", "[game][walker]"
) {
    constexpr int32 step_at = 5;
    riding_track track{[](int32 along) { return along >= step_at ? 1 : 0; }};
    const float32 face = static_cast<float32>(step_at) - (6.0F / track.voxel_size) - 0.5F;

    float32 risen_at_the_face = -1.0F;
    bool grounded_all_along   = true;
    track.mapper().key(keys::W, true);
    for (int32 tick = 0; tick < 300 && track.gone() < static_cast<float32>(step_at) + 1.0F;
         ++tick) {
        const float32 gone_before = track.gone();
        track.g.tick();
        grounded_all_along = grounded_all_along && track.g.grounded();
        if (gone_before < face && track.gone() >= face) {
            risen_at_the_face = track.risen();
        }
        if (track.gone() > face + 0.05F) {
            REQUIRE(track.risen() >= 1.0F - 0.02F);
        }
    }

    REQUIRE(grounded_all_along);
    REQUIRE(risen_at_the_face > 0.8F);
    REQUIRE(track.risen() == Catch::Approx(1.0F).margin(0.02F));
}

TEST_CASE(
    "the body that stops before a step comes back down", "[game][walker]"
) {
    constexpr int32 step_at = 5;
    riding_track track{[](int32 along) { return along >= step_at ? 1 : 0; }};

    track.mapper().key(keys::W, true);
    for (int32 tick = 0; tick < 400 && track.risen() < 0.3F; ++tick) {
        track.g.tick();
    }
    track.mapper().key(keys::W, false);
    REQUIRE(track.risen() >= 0.3F);

    track.g.run_for(1.0F);

    REQUIRE(track.g.grounded());
    const float32 rested = track.risen();
    REQUIRE(std::abs(rested - std::round(rested)) < 0.02F);
}

TEST_CASE(
    "over teeth the model dips less than the body and never below it", "[game][walker]"
) {
    riding_track track{[](int32 along) { return along >= 4 && (along / 2) % 2 == 0 ? 1 : 0; }};
    const auto& fighter = track.g.world.get<game::body_pose_component>(track.g.player);

    float32 body_low   = std::numeric_limits<float32>::max();
    float32 body_high  = std::numeric_limits<float32>::lowest();
    float32 model_low  = std::numeric_limits<float32>::max();
    float32 model_high = std::numeric_limits<float32>::lowest();

    track.mapper().key(keys::W, true);
    for (int32 tick = 0; tick < 600 && track.gone() < 20.0F; ++tick) {
        track.g.tick();
        REQUIRE(fighter.model_lift >= 0.0F);
        if (track.gone() < 7.0F) {
            continue;
        }
        const float32 body = track.at().y;
        body_low           = std::min(body_low, body);
        body_high          = std::max(body_high, body);
        model_low          = std::min(model_low, body + fighter.model_lift);
        model_high         = std::max(model_high, body + fighter.model_lift);
    }

    REQUIRE(body_high - body_low > 0.5F * track.voxel_size);
    REQUIRE(model_high - model_low < 0.6F * (body_high - body_low));
}

TEST_CASE(
    "falling from a jump the model comes down smoothly at any frame rate", "[game][walker]"
) {
    const float32 tick = GENERATE(display_tick_seconds, 1.0F / 240.0F, 1.0F / 97.0F);
    grounded_world g{tick, game_units_per_voxel};
    REQUIRE(g.settle());

    const auto& fighter = g.world.get<game::body_pose_component>(g.player);
    const auto drawn    = [&] {
        return ecs::shown_position_of(g.world, g.player).y + fighter.model_lift;
    };

    g.press_jump();
    float32 before   = drawn();
    float32 highest  = before;
    float32 backward = 0.0F;
    bool falling     = false;
    for (float32 elapsed = 0.0F; elapsed < 1.5F; elapsed += tick) {
        g.tick();
        const float32 now = drawn();
        falling           = falling || now < highest - 1.0F;
        if (falling) {
            backward = std::max(backward, now - before);
        }
        highest = std::max(highest, now);
        before  = now;
    }

    REQUIRE(falling);
    REQUIRE(g.grounded());
    REQUIRE(backward < 0.05F);
}

TEST_CASE(
    "a roll goes over a step instead of stopping at it", "[game][walker]"
) {
    constexpr int32 step_at = 3;
    riding_track track{[](int32 along) { return along >= step_at ? 1 : 0; }};
    const game::fighter_view fighter{track.g.world, track.g.player};

    track.mapper().key(keys::W, true);
    track.g.run_for(0.1F);
    track.mapper().key(keys::LEFT_CONTROL, true);
    track.g.next_tick();
    track.mapper().key(keys::LEFT_CONTROL, false);
    track.mapper().key(keys::W, false);
    REQUIRE(fighter.dodge().is_rolling());

    bool grounded_all_along = true;
    for (int32 tick = 0; tick < 120; ++tick) {
        track.g.tick();
        grounded_all_along = grounded_all_along && track.g.grounded();
    }

    REQUIRE(grounded_all_along);
    REQUIRE(track.gone() > static_cast<float32>(step_at));
    REQUIRE(track.risen() == Catch::Approx(1.0F).margin(0.02F));
}

TEST_CASE(
    "the lunges of a sword chain carry the body onto a step", "[game][walker]"
) {
    constexpr int32 step_at = 2;
    riding_track track{[](int32 along) { return along >= step_at ? 1 : 0; }};
    const game::fighter_view fighter{track.g.world, track.g.player};

    track.g.world.system<game::fighter_system>().arm(track.g.player, game::loadout::melee);
    track.g.tick();
    track.g.run_for(0.2F);
    REQUIRE(fighter.hands().has_weapon());

    track.mapper().key(keys::W, true);
    track.g.run_for(0.12F);
    track.mapper().key(keys::W, false);
    track.g.run_for(0.3F);

    for (int32 strike = 0; strike < 3; ++strike) {
        track.mapper().button(mouse::buttons::LEFT, true);
        track.g.next_tick();
        track.mapper().button(mouse::buttons::LEFT, false);
        for (int32 tick = 0; tick < 200 && !fighter.sword().can_cancel(); ++tick) {
            track.g.tick();
        }
    }
    track.g.run_for(1.0F);

    REQUIRE(fighter.sword().swing_count == 3);
    REQUIRE(track.g.grounded());
    REQUIRE(track.gone() > static_cast<float32>(step_at) - 0.4F);
    REQUIRE(track.risen() == Catch::Approx(1.0F).margin(0.02F));
}

TEST_CASE(
    "in the air a ledge is a wall: a jump that falls short does not climb it", "[game][walker]"
) {
    constexpr int32 ledge_at = 4;
    const float32 run_up     = GENERATE(0.05F, 0.12F, 0.2F, 0.28F, 0.36F);
    INFO("jumps after " << run_up << " s");
    riding_track track{[](int32 along) { return along >= ledge_at ? 3 : 0; }};

    float32 highest = 0.0F;
    track.mapper().key(keys::W, true);
    track.g.run_for(run_up);
    track.g.press_jump();
    const auto step = [&] {
        track.g.tick();
        highest = std::max(highest, track.risen());
    };
    REQUIRE(testing::wait_until([&] { return !track.g.grounded(); }, step, 10));
    REQUIRE(testing::wait_until([&] { return track.g.grounded(); }, step, 90));
    for (int32 tick = 0; tick < 15; ++tick) {
        step();
    }

    REQUIRE(highest > 1.5F);
    REQUIRE(highest < 2.6F);
    REQUIRE(track.g.grounded());
    REQUIRE(track.risen() == Catch::Approx(0.0F).margin(0.02F));
    REQUIRE(track.gone() < static_cast<float32>(ledge_at));
}

TEST_CASE(
    "a jump does not carry the body into a gap lower than itself", "[game][walker]"
) {
    constexpr int32 gap_at = 4;
    const float32 run_up   = GENERATE(0.05F, 0.12F, 0.2F, 0.28F, 0.36F);
    INFO("jumps after " << run_up << " s");
    riding_track track{[](int32) { return 0; }};

    auto& grid = *track.g.world.system<ecs::world_grid_system>().grid();
    for (int32 along = gap_at; along <= 12; ++along) {
        for (int32 aside = -3; aside <= 3; ++aside) {
            for (int32 up = 1; up <= 8; ++up) {
                const vec3i offset = track.along_x ?
                    vec3i{along * track.ahead, up, aside} :
                    vec3i{aside, up, along * track.ahead};
                grid.set_voxel(
                    (track.origin + offset) * game_units_per_voxel,
                    up == 2 ? color_ids::air : color_ids::red[6]
                );
            }
        }
    }
    track.g.run_for(0.1F);

    float32 furthest = 0.0F;
    track.mapper().key(keys::W, true);
    track.g.run_for(run_up);
    track.g.press_jump();
    const auto step = [&] {
        track.g.tick();
        furthest = std::max(furthest, track.gone());
    };
    REQUIRE(testing::wait_until([&] { return !track.g.grounded(); }, step, 10));
    REQUIRE(testing::wait_until([&] { return track.g.grounded(); }, step, 90));
    for (int32 tick = 0; tick < 15; ++tick) {
        step();
    }

    REQUIRE(furthest < static_cast<float32>(gap_at) - 0.3F);
    REQUIRE(track.g.grounded());
    REQUIRE(track.risen() == Catch::Approx(0.0F).margin(0.02F));
}

TEST_CASE(
    "a sprint runs half again as fast and spends stamina slowly", "[game][sprint]"
) {
    guard_stand s;
    const game::fighter_tuning tuning{s.g.world};
    const auto& controller = s.g.world.system<game::body_drive_system>().tuning();
    const float32 run      = controller.run_speed;

    s.mapper.key(keys::W, true);
    s.g.run_for(0.6F);
    REQUIRE(s.planar_speed() == Catch::Approx(run).epsilon(0.02));
    REQUIRE_FALSE(s.state.locomotion().sprinting);

    const float32 full = s.state.stamina().stamina;
    s.mapper.key(keys::LEFT_SHIFT, true);
    s.g.run_for(0.5F);
    CHECK(s.state.locomotion().sprinting);
    CHECK(s.planar_speed() == Catch::Approx(run * tuning.drive().sprint_pace).epsilon(0.02));
    const float32 spent = full - s.state.stamina().stamina;
    CHECK(spent == Catch::Approx(0.5F * tuning.stamina().sprint_per_second).epsilon(0.1));
    const quat root = s.g.world.get<ecs::transform_component>(s.g.player).get_rotation();
    const quat pose =
        s.g.world.get<ecs::transform_component>(s.state.rig().get_pose()).get_rotation();
    const vec3f up   = math::rotation_matrix(root * pose) * vec3f{0.0F, 1.0F, 0.0F};
    const vec3f face = math::rotation_matrix(root) * vec3f{0.0F, 0.0F, 1.0F};
    CHECK(math::dot(up, face) > 0.05F);

    s.mapper.key(keys::LEFT_SHIFT, false);
    s.g.run_for(0.5F);
    CHECK_FALSE(s.state.locomotion().sprinting);
    CHECK(s.planar_speed() == Catch::Approx(run).epsilon(0.02));
    s.mapper.key(keys::W, false);
}

TEST_CASE(
    "a spent bar ends the sprint until Shift is pressed again", "[game][sprint]"
) {
    guard_stand s;
    const game::fighter_tuning tuning{s.g.world};
    tuning.stamina().sprint_per_second = 400.0F;

    s.mapper.key(keys::W, true);
    s.mapper.key(keys::LEFT_SHIFT, true);
    s.g.run_for(0.4F);
    CHECK_FALSE(s.state.locomotion().sprinting);
    CHECK(s.state.stamina().stamina == 0.0F);

    s.g.run_for(1.0F);
    CHECK(s.state.stamina().stamina > 0.0F);
    CHECK_FALSE(s.state.locomotion().sprinting);

    s.mapper.key(keys::LEFT_SHIFT, false);
    s.g.next_tick();
    s.mapper.key(keys::LEFT_SHIFT, true);
    s.g.next_tick();
    s.g.tick();
    CHECK(s.state.locomotion().sprinting);
    s.mapper.key(keys::LEFT_SHIFT, false);
    s.mapper.key(keys::W, false);
}

TEST_CASE(
    "a dodge after a sprint waits for a whole segment", "[game][sprint][dodge]"
) {
    guard_stand s;
    s.mapper.key(keys::W, true);
    s.mapper.key(keys::LEFT_SHIFT, true);
    s.g.run_for(0.5F);
    REQUIRE(s.state.locomotion().sprinting);

    s.mapper.key(keys::LEFT_CONTROL, true);
    s.g.tick();
    s.mapper.key(keys::LEFT_CONTROL, false);
    CHECK(s.state.dodge().count == 0);
    s.mapper.key(keys::LEFT_SHIFT, false);
    s.mapper.key(keys::W, false);
}

TEST_CASE(
    "a block, a strike and too heavy a load stop the sprint", "[game][sprint]"
) {
    guard_stand s;
    const game::fighter_tuning tuning{s.g.world};
    const auto& controller = s.g.world.system<game::body_drive_system>().tuning();
    const float32 run      = controller.run_speed;
    s.mapper.key(keys::W, true);
    s.mapper.key(keys::LEFT_SHIFT, true);
    s.g.run_for(0.4F);
    REQUIRE(s.state.locomotion().sprinting);

    s.mapper.button(mouse::buttons::RIGHT, true);
    s.g.run_for(0.4F);
    CHECK_FALSE(s.state.locomotion().sprinting);
    CHECK(s.planar_speed() == Catch::Approx(run * tuning.drive().guard_speed_scale).epsilon(0.02));
    s.mapper.button(mouse::buttons::RIGHT, false);
    s.g.run_for(0.4F);
    REQUIRE(s.state.locomotion().sprinting);

    s.mapper.button(mouse::buttons::LEFT, true);
    s.g.tick();
    s.mapper.button(mouse::buttons::LEFT, false);
    s.g.run_for(0.1F);
    CHECK_FALSE(s.state.locomotion().sprinting);
    s.g.run_for(1.0F);

    s.g.world.system<game::stamina_system>().bar(s.g.player, true);
    s.g.run_for(0.2F);
    CHECK_FALSE(s.state.locomotion().sprinting);
    s.mapper.key(keys::LEFT_SHIFT, false);
    s.mapper.key(keys::W, false);
}

TEST_CASE(
    "a jump from a sprint keeps its speed, and a dodge waits for the bar to refill",
    "[game][sprint][dodge]"
) {
    guard_stand s;
    const game::fighter_tuning tuning{s.g.world};
    const auto& controller = s.g.world.system<game::body_drive_system>().tuning();
    const float32 sprint   = controller.run_speed * tuning.drive().sprint_pace;
    s.mapper.key(keys::W, true);
    s.mapper.key(keys::LEFT_SHIFT, true);
    s.g.run_for(0.5F);
    REQUIRE(s.state.locomotion().sprinting);

    s.mapper.key(keys::SPACE, true);
    s.g.next_tick();
    s.mapper.key(keys::SPACE, false);
    s.g.run_for(0.15F);
    REQUIRE(s.state.locomotion().air != game::air_state::ground);
    CHECK(s.state.locomotion().sprinting);
    CHECK(s.planar_speed() == Catch::Approx(sprint).epsilon(0.02));
    REQUIRE(s.g.settle());

    s.mapper.key(keys::LEFT_SHIFT, false);
    const auto& stamina = tuning.stamina();
    s.g.run_for(stamina.regen_delay + (stamina.segment / stamina.regen) + 0.1F);
    s.mapper.key(keys::LEFT_CONTROL, true);
    s.g.next_tick();
    s.mapper.key(keys::LEFT_CONTROL, false);
    CHECK(s.state.dodge().is_dodging());
    CHECK_FALSE(s.state.locomotion().sprinting);
    s.mapper.key(keys::W, false);
}

namespace {

struct mouse_turn {
    guard_stand& s;
    float32 frame;
    float32 report_seconds;

    template <typename Wanted, typename Seen>
    auto run(
        float32 seconds, Wanted wanted, Seen seen
    ) -> void {
        const float32 per_count = s.mapper.settings().look_degrees_per_count;
        s.mapper.cursor_at(0.0, 0.0);
        float32 elapsed  = 0.0F;
        float32 reported = 0.0F;
        while (elapsed < seconds) {
            elapsed += frame;
            if (elapsed - reported >= report_seconds) {
                reported += report_seconds * std::floor((elapsed - reported) / report_seconds);
                s.mapper.cursor_at(static_cast<float64>(wanted(reported) / per_count), 0.0);
            }
            s.g.world.update(frame);
            seen(elapsed);
        }
    }
};

[[nodiscard]] auto shown_body_yaw(
    const guard_stand& s
) -> float32 {
    const mat4f& shown = ecs::shown_matrix_of(s.g.world, s.g.player);
    const vec3f ahead  = (shown * vec3f{0.0F, 0.0F, 1.0F}) - (shown * vec3f{0.0F, 0.0F, 0.0F});
    return math::degrees(std::atan2(ahead.x, ahead.z));
}

[[nodiscard]] auto shown_camera_yaw(
    guard_stand& s
) -> float32 {
    return s.g.world.system<client::local_control_system>().shown_look_yaw_degrees();
}

}  // namespace

TEST_CASE(
    "the camera turns as evenly under a 125 Hz mouse as under a 1000 Hz one", "[game][shown]"
) {
    const float32 frame   = GENERATE(1.0F / 144.0F, 1.0F / 240.0F, 1.0F / 1000.0F);
    const float32 turning = GENERATE(180.0F, 540.0F);
    std::vector<float32> seen[2];
    for (const auto [index, report] : {std::pair{0, 0.008F}, std::pair{1, 0.001F}}) {
        guard_stand s{frame};
        mouse_turn{s, frame, report}.run(
            0.7F,
            [&](float32 at) { return turning * at; },
            [&](float32) { seen[index].push_back(shown_camera_yaw(s)); }
        );
    }
    float32 apart   = 0.0F;
    float32 slowest = std::numeric_limits<float32>::max();
    float32 fastest = 0.0F;
    const auto from = static_cast<std::size_t>(std::lround(0.2F / frame));
    for (std::size_t i = from; i < seen[0].size(); ++i) {
        apart = std::max(apart, std::abs(seen[0][i] - seen[1][i]));
    }
    const std::size_t per_tick = std::max<std::size_t>(
        1, static_cast<std::size_t>(std::lround(ecs::world::tick_seconds / frame))
    );
    for (std::size_t i = from + per_tick; i < seen[0].size(); i += per_tick) {
        const float32 rate =
            (seen[0][i] - seen[0][i - per_tick]) / (static_cast<float32>(per_tick) * frame);
        slowest = std::min(slowest, rate);
        fastest = std::max(fastest, rate);
    }
    INFO(
        "frame " << 1.0F / frame << " Hz, turning " << turning << " deg/s: apart " << apart
                 << ", rate " << slowest << ".." << fastest
    );
    CHECK(apart < turning * 0.01F);
    CHECK(slowest > turning * 0.9F);
    CHECK(fastest < turning * 1.1F);
}

TEST_CASE(
    "a guard turned by a 125 Hz mouse stays on the camera every frame", "[game][guard][shown]"
) {
    const float32 frame   = GENERATE(1.0F / 144.0F, 1.0F / 240.0F);
    const float32 turning = GENERATE(180.0F, 360.0F, 540.0F);
    guard_stand s{frame};
    s.mapper.button(mouse::buttons::RIGHT, true);
    s.g.run_for(0.3F);
    REQUIRE(s.state.shield().guarding);

    float32 most = 0.0F;
    mouse_turn{s, frame, 0.008F}.run(
        0.5F,
        [&](float32 at) { return turning * at; },
        [&](float32 at) {
            if (at > 0.2F) {
                most = std::max(
                    most, std::abs(std::remainder(shown_camera_yaw(s) - shown_body_yaw(s), 360.0F))
                );
            }
        }
    );
    INFO("frame " << 1.0F / frame << " Hz, turning " << turning << " deg/s, most lag " << most);
    CHECK(most < 0.05F);
}

TEST_CASE(
    "a body walking sideways stays at its angle to the camera under a 125 Hz mouse", "[game][shown]"
) {
    const float32 frame    = GENERATE(1.0F / 144.0F, 1.0F / 240.0F);
    const float32 turning  = GENERATE(90.0F, 180.0F, 270.0F);
    const auto [key, side] = GENERATE(std::pair{keys::D, 90.0F}, std::pair{keys::A, -90.0F});
    guard_stand s{frame};
    s.mapper.key(key, true);
    s.g.run_for(0.3F);
    REQUIRE_FALSE(s.state.shield().guarding);

    float32 most = 0.0F;
    mouse_turn{s, frame, 0.008F}.run(
        0.5F,
        [&](float32 at) { return turning * at; },
        [&](float32 at) {
            if (at > 0.2F) {
                most = std::max(
                    most,
                    std::abs(std::remainder(shown_camera_yaw(s) + side - shown_body_yaw(s), 360.0F))
                );
            }
        }
    );
    s.mapper.key(key, false);
    INFO(
        "frame " << 1.0F / frame << " Hz, turning " << turning << " deg/s, side " << side
                 << ", most lag " << most
    );
    CHECK(most < 0.05F);
}

TEST_CASE(
    "a body walking sideways and flicked back and forth turns no faster than its limit",
    "[game][shown]"
) {
    const float32 frame = 1.0F / 144.0F;
    const auto [amplitude, period] =
        GENERATE(std::pair{20.0F, 1.0F}, std::pair{40.0F, 0.6F}, std::pair{60.0F, 0.5F});
    guard_stand s{frame};
    s.mapper.key(keys::D, true);
    s.g.run_for(0.3F);

    float32 before  = shown_body_yaw(s);
    float32 largest = 0.0F;
    mouse_turn{s, frame, 0.008F}.run(
        1.2F,
        [&](float32 at) {
            return amplitude * std::sin(2.0F * std::numbers::pi_v<float32> * at / period);
        },
        [&](float32 at) {
            const float32 now = shown_body_yaw(s);
            if (at > 0.2F) {
                largest = std::max(largest, std::abs(std::remainder(now - before, 360.0F)));
            }
            before = now;
        }
    );
    s.mapper.key(keys::D, false);
    const float32 limit =
        s.g.world.get<game::locomotion_component>(s.g.player).get_turn_degrees_per_second();
    INFO("flick " << amplitude << " deg every " << period << " s: largest step " << largest);
    CHECK(largest <= (limit * frame) + 0.01F);
}

TEST_CASE(
    "a guard flicked past its turn limit turns smoothly, without jumping back",
    "[game][guard][shown]"
) {
    const float32 frame            = 1.0F / 144.0F;
    const auto [amplitude, period] = GENERATE(std::pair{60.0F, 0.5F}, std::pair{90.0F, 0.3F});
    guard_stand s{frame};
    s.mapper.button(mouse::buttons::RIGHT, true);
    s.g.run_for(0.3F);
    REQUIRE(s.state.shield().guarding);

    constexpr float32 report_seconds = 0.008F;
    const float32 per_count          = s.mapper.settings().look_degrees_per_count;
    s.mapper.cursor_at(0.0, 0.0);
    const auto shown_yaw = [&] {
        const mat4f& shown = ecs::shown_matrix_of(s.g.world, s.g.player);
        const vec3f ahead  = (shown * vec3f{0.0F, 0.0F, 1.0F}) - (shown * vec3f{0.0F, 0.0F, 0.0F});
        return math::degrees(std::atan2(ahead.x, ahead.z));
    };
    float32 elapsed  = 0.0F;
    float32 reported = 0.0F;
    float32 before   = shown_yaw();
    float32 heading  = 0.0F;
    float32 largest  = 0.0F;
    uint32 reversals = 0;
    while (elapsed < 1.2F) {
        elapsed += frame;
        if (elapsed - reported >= report_seconds) {
            reported += report_seconds * std::floor((elapsed - reported) / report_seconds);
            const float32 wanted =
                amplitude * std::sin(2.0F * std::numbers::pi_v<float32> * reported / period);
            s.mapper.cursor_at(wanted / per_count, 0.0);
        }
        s.g.world.update(frame);
        const float32 now   = shown_yaw();
        const float32 moved = std::remainder(now - before, 360.0F);
        before              = now;
        if (elapsed < 0.2F) {
            continue;
        }
        largest = std::max(largest, std::abs(moved));
        if (std::abs(moved) > 0.3F) {
            reversals += heading * moved < 0.0F ? 1 : 0;
            heading = moved;
        }
    }
    const float32 limit =
        s.g.world.get<game::locomotion_component>(s.g.player).get_turn_degrees_per_second();
    const auto turns = static_cast<uint32>(std::ceil(2.0F * 1.0F / period));
    INFO(
        "flick " << amplitude << " deg every " << period << " s: largest step " << largest
                 << ", reversals " << reversals << " of " << turns
    );
    const float32 report_step =
        amplitude * 2.0F * std::numbers::pi_v<float32> / period * report_seconds;
    CHECK(largest < std::max(limit * frame, report_step) + 0.3F);
    CHECK(reversals <= turns);
}
