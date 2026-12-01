#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

import std;

import vw.core;
import vw.world.content;
import vw.world;
import vw.game;
import vw.game.client;
import vw.gfx;

using namespace vw;
using Catch::Approx;

namespace {

constexpr float32 tick_seconds = 1.0F / 60.0F;
constexpr float32 arm          = 40.0F;
constexpr float32 head_height  = 10.0F;
constexpr float32 pivot_rise   = 5.0F;
constexpr float32 skin         = 2.0F;
constexpr float32 probe        = 4.0F;

struct stage {
    ecs::world world;
    client::third_person_camera_controller rig{
        world,
        client::third_person_camera_params{
            .arm_length     = arm,
            .arm_length_min = 1.0F,
            .arm_length_max = 200.0F,
            .target_offset  = {0.0F, head_height, 0.0F},
            .collision_skin = skin,
            .pivot_rise     = pivot_rise,
            .probe_radius   = probe,
        }
    };
    ecs::entity hero =
        world.create()
            .with<ecs::hierarchy_component>()
            .with<ecs::transform_component>()
            .get_entity();
    ecs::world_grid* grid = nullptr;

    stage() {
        constexpr int32 side = ecs::chunk::size;
        auto made            = std::make_unique<ecs::world_grid>(world, 1);
        grid                 = made.get();
        world.system<ecs::world_grid_system>().set_grid(std::move(made));
        auto& models = world.system<ecs::model_system>();
        for (int32 cz = -2; cz <= 1; ++cz) {
            for (int32 cx = -2; cx <= 1; ++cx) {
                for (int32 cy = -1; cy <= 0; ++cy) {
                    auto empty =
                        models
                            .publish_static(
                                vw::content::model_draft::create({side, side, side}).value()
                            )
                            .value();
                    static_cast<void>(grid->place_chunk(
                        {cx, cy, cz}, std::make_shared<vw::content::chunk_volume>(std::move(empty))
                    ));
                }
                grid->register_column({cx, cz}, {-1, 0});
            }
        }
    }

    auto wall(
        const vec3i& centre, const vec3i& size
    ) -> void {
        const vec3i low = centre - (size / 2);
        static_cast<void>(grid->fill_voxels(low, low + size - vec3i{1, 1, 1}, color_ids::gray[9]));
        settle();
    }

    auto clear(
        const vec3i& centre, const vec3i& size
    ) -> void {
        const vec3i low = centre - (size / 2);
        static_cast<void>(grid->fill_voxels(low, low + size - vec3i{1, 1, 1}, color_ids::air));
        settle();
    }

    auto model(
        const vec3f& centre, const vec3i& size
    ) -> ecs::entity {
        auto model = vw::content::model_draft::create(size);
        REQUIRE(model->fill(color_ids::gray[9]));
        REQUIRE(model->set_pivot({
            static_cast<float32>(size.x) * 0.5F,
            static_cast<float32>(size.y) * 0.5F,
            static_cast<float32>(size.z) * 0.5F,
        }));

        const auto ent =
            world.create()
                .with<ecs::hierarchy_component>()
                .with<ecs::transform_component>()
                .with<ecs::spatial_component>()
                .with<ecs::model_component>()
                .get_entity();
        world.system<ecs::model_system>().replace_content(ent, std::move(*model)).value();
        world.edit<ecs::spatial_component>(ent).layer = ecs::spatial_layer::prop;
        world.edit<ecs::transform_component>(ent).set_position(centre);
        settle();
        return ent;
    }

    auto settle() -> void {
        world.update(tick_seconds);
    }

    auto look(
        float32 pitch_degrees, float32 delta_time = tick_seconds
    ) -> vec3f {
        rig.update(hero, 0.0F, pitch_degrees, 0.0F, false, delta_time);
        return rig.get_pose().position;
    }
};

}  // namespace

TEST_CASE(
    "the camera turns about a point above the head, not about the head", "[camera][third_person]"
) {
    stage s;
    s.settle();

    const vec3f level = s.look(0.0F);

    CHECK(level.x == Approx(0.0F).margin(1e-3F));
    CHECK(level.y == Approx(head_height + pivot_rise).margin(1e-3F));
    CHECK(level.z == Approx(-arm).margin(1e-3F));
}

TEST_CASE(
    "looking up pulls the camera in and looking down lets it out", "[camera][third_person]"
) {
    stage s;
    s.settle();
    const auto& params = s.rig.get_params();

    s.look(0.0F);
    const float32 level = s.rig.get_actual_arm_length();

    s.look(params.look_up_full_degrees);
    const float32 up = s.rig.get_actual_arm_length();

    s.look(-params.look_down_full_degrees, 10.0F);
    const float32 down = s.rig.get_actual_arm_length();

    CHECK(level == Approx(arm));
    CHECK(up == Approx(arm * params.look_up_arm_share));
    CHECK(down == Approx(arm * params.look_down_arm_share));

    s.look(params.look_up_full_degrees * 0.5F);
    const float32 halfway = s.rig.get_actual_arm_length();
    CHECK(halfway < level);
    CHECK(halfway > up);
}

TEST_CASE(
    "looking up does not sink the camera under the feet", "[camera][third_person]"
) {
    stage s;
    s.settle();

    const vec3f eye = s.look(s.rig.get_params().look_up_full_degrees);

    CHECK(eye.y > 0.0F);
}

TEST_CASE(
    "a wall behind stops the camera in front of its face", "[camera][third_person]"
) {
    stage s;
    s.wall({0, 15, -28}, {64, 64, 16});
    const float32 face = -20.0F;

    const vec3f eye = s.look(0.0F);

    CHECK(eye.z == Approx(face + skin).margin(1e-2F));
}

TEST_CASE(
    "a ledge beside the line of sight still stops the camera", "[camera][third_person]"
) {
    stage s;
    s.wall({10, 15, -28}, {16, 64, 16});
    const float32 face = -20.0F;

    const vec3f eye = s.look(0.0F);

    CHECK(eye.x == Approx(0.0F).margin(1e-3F));
    CHECK(eye.z == Approx(face + skin).margin(0.2F));
}

TEST_CASE(
    "the camera snaps in at a wall and eases back out", "[camera][third_person]"
) {
    stage s;
    s.wall({0, 15, -28}, {64, 64, 16});
    const float32 near = s.look(0.0F).z;

    s.clear({0, 15, -28}, {64, 64, 16});

    const float32 just_after = s.look(0.0F).z;
    CHECK(just_after < near);
    CHECK(just_after > -arm);

    float32 settled = just_after;
    for (uint32 frame = 0; frame < 240; ++frame) {
        settled = s.look(0.0F).z;
    }
    CHECK(settled == Approx(-arm).margin(1e-2F));
}

TEST_CASE(
    "the shoulder shift does not carry the pivot into a wall", "[camera][third_person]"
) {
    stage s;
    s.wall({16, 15, 0}, {16, 64, 128});
    const float32 face = 8.0F;

    vec3f eye{};
    for (uint32 frame = 0; frame < 240; ++frame) {
        s.rig.update(s.hero, 0.0F, 0.0F, 0.0F, true, tick_seconds);
        eye = s.rig.get_pose().position;
    }

    CHECK(eye.x < face);
}

TEST_CASE(
    "under a ceiling lower than the head the camera stays below it", "[camera][third_person]"
) {
    stage s;
    s.rig.get_params().pivot_rise = 0.0F;
    const float32 ceiling         = head_height - 2.0F;
    s.wall({0, static_cast<int32>(ceiling) + 8, 0}, {256, 16, 256});

    const vec3f eye = s.look(0.0F);

    CHECK(eye.y < ceiling);
    CHECK(eye.y == Approx(ceiling - skin).margin(1e-2F));
    CHECK(eye.z < -arm * 0.25F);
}

TEST_CASE(
    "neither the body the camera follows nor a thing on the ground stops its rays",
    "[camera][third_person]"
) {
    stage s;
    const auto skull = s.model({0.0F, head_height - 2.0F, 0.0F}, {8, 4, 8});
    s.world.system<ecs::hierarchy_system>().set_parent(skull, s.hero);
    static_cast<void>(s.model({0.0F, head_height + pivot_rise, -20.0F}, {16, 16, 16}));
    s.settle();

    const vec3f eye = s.look(0.0F);

    CHECK(eye.y == Approx(head_height + pivot_rise).margin(1e-3F));
    CHECK(eye.z == Approx(-arm).margin(1e-3F));
}

TEST_CASE(
    "the camera's height trails a body that pops up and catches it", "[camera][third_person]"
) {
    stage s;
    s.rig.get_params().height_follow_seconds = 0.1F;
    s.settle();
    const float32 level = s.look(0.0F).y;

    s.world.edit<ecs::transform_component>(s.hero).set_position({0.0F, 8.0F, 0.0F});
    s.settle();

    const float32 just_after = s.look(0.0F).y;
    CHECK(just_after > level);
    CHECK(just_after < level + 4.0F);

    float32 settled = just_after;
    for (uint32 frame = 0; frame < 120; ++frame) {
        settled = s.look(0.0F).y;
    }
    CHECK(settled == Approx(level + 8.0F).margin(1e-2F));

    s.world.edit<ecs::transform_component>(s.hero).set_position({0.0F, 500.0F, 0.0F});
    s.settle();
    CHECK(s.look(0.0F).y == Approx(level + 500.0F).margin(1e-2F));
}
