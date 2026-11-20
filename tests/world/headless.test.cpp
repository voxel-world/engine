#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

import std;

import vw.core;
import vw.world.content;
import vw.world;

using namespace vw;
using namespace vw::ecs;

namespace {

auto make_cube(
    world& w, vw::content::model_registry& models, const char* name
) -> entity {
    auto model = models.create(name, 4, 4, 4);
    model->fill(color_ids::green[4]);

    const auto ent = w.create().with<transform_component>().with<model_component>().get_entity();
    w.edit<ecs::model_component>(ent).set_model(std::move(model));
    w.modify(ent).with<spatial_component>();
    return ent;
}

}  // namespace

TEST_CASE(
    "world runs without a graphics device", "[world]"
) {
    world w;
    auto& models = w.resource<vw::content::model_registry>();

    const auto ent = make_cube(w, models, "cube");
    w.step();

    REQUIRE(w.has<spatial_component>(ent));
    REQUIRE(w.get<spatial_bounds_component>(ent).bounds.size().x > 0.0F);
}

TEST_CASE(
    "moving a transform refreshes the spatial bounds", "[world]"
) {
    world w;
    auto& models = w.resource<vw::content::model_registry>();

    const auto ent = make_cube(w, models, "cube");
    w.step();

    const auto before = w.get<spatial_bounds_component>(ent).bounds;

    w.edit<ecs::transform_component>(ent).set_position(vec3f{100.0F, 0.0F, 0.0F});
    w.step();

    const auto after = w.get<spatial_bounds_component>(ent).bounds;
    REQUIRE(after.min.x > before.min.x + 50.0F);
}

TEST_CASE(
    "a moved viewer is reported to the world grid", "[world]"
) {
    world w;

    const auto ent =
        w.create().with<transform_component>().with<world_view_component>().get_entity();
    w.step();
    w.registry().clear_requested<world_view_component>();

    w.edit<ecs::transform_component>(ent).set_position(vec3f{0.0F, 0.0F, 64.0F});
    w.step();

    REQUIRE(std::ranges::contains(w.registry().requested<world_view_component>(), ent));
}

TEST_CASE(
    "voxels survive a round trip through the model registry", "[world]"
) {
    vw::content::model_registry models;

    auto model = models.create("scratch", 16, 16, 16);
    model->set_voxel(1, 2, 3, color_ids::brown[0]);

    REQUIRE(models.get("scratch")->get_color(1, 2, 3) == color_ids::brown[0]);
    REQUIRE(models.get("scratch")->is_empty(4, 5, 6));
}

TEST_CASE(
    "chunk occupancy matches the voxel volume bit for bit", "[world][occupancy]"
) {
    vw::content::model_identity_pool identity_pool;
    vw::content::page_pool pages;

    constexpr int32 side = vw::content::voxel_occupancy::side;
    vw::content::model model{identity_pool, pages, side, side, side};

    vw::content::model_writer writer{model};

    for (int32 x = 0; x < 8; ++x) {
        for (int32 y = 0; y < 8; ++y) {
            for (int32 z = 0; z < 8; ++z) {
                writer.set(x, y, z, color_ids::gray[6]);
            }
        }
    }

    uint32 state = 4242;
    for (int32 i = 0; i < 4000; ++i) {
        state         = (state * 1664525U) + 1013904223U;
        const int32 x = static_cast<int32>((state >> 8) % side);
        const int32 y = static_cast<int32>((state >> 14) % side);
        const int32 z = static_cast<int32>((state >> 20) % side);
        writer.set(x, y, z, color_ids::amber[4]);
    }

    vw::content::voxel_occupancy occupancy;
    REQUIRE(model.build_occupancy(occupancy));

    std::size_t mismatches = 0;
    for (int32 x = 0; x < side; ++x) {
        for (int32 y = 0; y < side; ++y) {
            for (int32 z = 0; z < side; ++z) {
                if (occupancy.test(x, y, z) == model.is_empty(x, y, z)) {
                    ++mismatches;
                }
            }
        }
    }
    REQUIRE(mismatches == 0);
}

TEST_CASE(
    "chunk occupancy declines models that are not 64 cubes", "[world][occupancy]"
) {
    vw::content::model_identity_pool identity_pool;
    vw::content::page_pool pages;
    vw::content::model model{identity_pool, pages, 32, 32, 32};

    vw::content::voxel_occupancy occupancy;
    REQUIRE_FALSE(model.build_occupancy(occupancy));
}

TEST_CASE(
    "a collider without a model still gets spatial bounds", "[world]"
) {
    world w;

    const auto ent =
        w.create()
            .with<transform_component>()
            .with<spatial_component>()
            .with<collider_component>()
            .get_entity();

    w.edit<ecs::spatial_component>(ent).layer = spatial_layer::character;
    w.edit<ecs::collider_component>(ent).set_body(
        vec3f{12.0F, 24.0F, 12.0F}, vec3f{0.0F, 12.0F, 0.0F}
    );
    w.edit<ecs::transform_component>(ent).set_position(vec3f{100.0F, 40.0F, -20.0F});
    w.step();

    const auto bounds = w.get<spatial_bounds_component>(ent).bounds;

    REQUIRE(bounds.min.y == 40.0F);
    REQUIRE(bounds.max.y == 64.0F);
    REQUIRE(bounds.size().x == 12.0F);

    std::vector<entity> found;
    w.system<spatial_system>().query_all(
        spatial::aabb{vec3f{96.0F, 36.0F, -24.0F}, vec3f{104.0F, 44.0F, -16.0F}},
        found,
        spatial_layer::character
    );
    REQUIRE(std::ranges::find(found, ent) != found.end());
}

TEST_CASE(
    "voxel scale reaches the bounds once", "[world]"
) {
    world w;
    auto& models = w.resource<vw::content::model_registry>();

    constexpr int32 world_units_per_voxel = 16;
    constexpr int32 side                  = 4;

    auto model = std::make_shared<vw::content::model>(
        models.get_identity_pool(), models.get_page_pool(), side, side, side, world_units_per_voxel
    );
    model->fill(color_ids::green[4]);

    const auto ent = w.create().with<transform_component>().with<model_component>().get_entity();
    w.edit<ecs::model_component>(ent).set_model(std::move(model));
    w.modify(ent).with<spatial_component>();
    w.edit<ecs::transform_component>(ent).set_scale(
        vec3f{
            static_cast<float32>(world_units_per_voxel),
            static_cast<float32>(world_units_per_voxel),
            static_cast<float32>(world_units_per_voxel)
        }
    );
    w.step();

    const auto bounds = w.get<spatial_bounds_component>(ent).bounds;
    REQUIRE(bounds.size().x == static_cast<float32>(side * world_units_per_voxel));
    REQUIRE(bounds.size().y == static_cast<float32>(side * world_units_per_voxel));
    REQUIRE(bounds.size().z == static_cast<float32>(side * world_units_per_voxel));
}

TEST_CASE(
    "an entity with both a model and a collider is bounded by both", "[world]"
) {
    world w;
    auto& models = w.resource<vw::content::model_registry>();

    const auto ent = make_cube(w, models, "cube");
    w.modify(ent).with<collider_component>();
    w.edit<ecs::collider_component>(ent).set_body(
        vec3f{2.0F, 100.0F, 2.0F}, vec3f{0.0F, 0.0F, 0.0F}
    );
    w.step();

    const auto bounds = w.get<spatial_bounds_component>(ent).bounds;
    REQUIRE(bounds.size().x >= 4.0F);
    REQUIRE(bounds.size().y >= 100.0F);
}

TEST_CASE(
    "every system reports its own timing", "[world]"
) {
    world w;
    w.step();

    const auto timings = w.get_system_timings();

    REQUIRE(timings.size() == 12);
    REQUIRE_FALSE(std::ranges::contains(timings, "lod", &system_timing::name));
    REQUIRE_FALSE(std::ranges::contains(timings, "particle", &system_timing::name));
    for (const auto& timing : timings) {
        REQUIRE_FALSE(timing.name.empty());
        REQUIRE(timing.ms >= 0.0F);
    }
}

TEST_CASE(
    "removing a model is reported as a model change", "[world]"
) {
    world w;
    auto& models = w.resource<vw::content::model_registry>();

    const auto ent = make_cube(w, models, "cube");
    w.step();
    w.update(0.0F);

    w.modify(ent).without<model_component>();
    w.step();

    REQUIRE(std::ranges::contains(w.changed<model_component>(), ent));
}

// см. docs/architecture/world.md#мировая-сетка
TEST_CASE(
    "picking through shapes finds the voxel a check of every model finds", "[world]"
) {
    world w;
    auto& models = w.resource<vw::content::model_registry>();

    std::vector<entity> all;
    for (int32 index = 0; index < 6; ++index) {
        all.push_back(make_cube(w, models, std::format("cube{}", index).c_str()));
    }
    auto& placing = w.system<transform_system>();
    w.edit<ecs::transform_component>(all[1]).set_position(vec3f{6.0F, 1.0F, 3.0F});
    w.edit<ecs::transform_component>(all[1]).set_rotation(
        math::quat_look_y(vec3f{1.0F, 0.0F, 1.0F})
    );
    w.edit<ecs::transform_component>(all[2]).set_position(vec3f{-5.0F, 2.0F, 8.0F});
    w.edit<ecs::transform_component>(all[2]).set_scale(vec3f{3.0F, 1.0F, 2.0F});
    w.edit<ecs::transform_component>(all[3]).set_position(vec3f{2.0F, -3.0F, 14.0F});
    w.edit<ecs::transform_component>(all[3]).set_rotation(
        math::quat_look_y(vec3f{-1.0F, 0.0F, 2.0F})
    );
    w.modify(all[3]).with<hierarchy_component>();
    w.modify(all[4]).with<hierarchy_component>();
    w.system<hierarchy_system>().set_parent(all[4], all[3]);
    w.edit<ecs::transform_component>(all[4]).set_position(vec3f{0.0F, 4.0F, 0.0F});
    w.edit<ecs::transform_component>(all[5]).set_position(vec3f{300.0F, 0.0F, 300.0F});
    w.edit<ecs::transform_component>(all[5]).set_scale(vec3f{100.0F, 100.0F, 100.0F});
    w.step();

    auto& spatial = w.system<spatial_system>();
    std::vector<entity> candidates;
    std::mt19937 dice{5U};
    std::uniform_real_distribution<float32> spread{-12.0F, 24.0F};
    uint32 hits = 0;
    for (int32 shot = 0; shot < 400; ++shot) {
        const vec3f from{spread(dice), spread(dice), -40.0F};
        const vec3f to{spread(dice) * 20.0F, spread(dice), 700.0F};
        const spatial::ray ray{from, to};
        const auto picked   = spatial.voxel_ray_cast(ray, candidates);
        const auto expected = spatial.closest_voxel_hit(ray, all);
        REQUIRE(picked.has_value() == expected.has_value());
        if (picked) {
            ++hits;
            CHECK(picked->ent == expected->ent);
            CHECK(picked->voxel_pos == expected->voxel_pos);
        }
    }
    CHECK(hits > 50);
}

TEST_CASE(
    "a moved model is picked where it went, and a destroyed one is not picked", "[world]"
) {
    world w;
    auto& models = w.resource<vw::content::model_registry>();

    const auto cube = make_cube(w, models, "cube");
    w.step();
    const spatial::ray there{vec3f{2.0F, 2.0F, -10.0F}, vec3f{2.0F, 2.0F, 30.0F}};
    const spatial::ray here{vec3f{502.0F, 2.0F, -10.0F}, vec3f{502.0F, 2.0F, 30.0F}};
    std::vector<entity> candidates;
    REQUIRE(w.system<spatial_system>().voxel_ray_cast(there, candidates));

    w.edit<ecs::transform_component>(cube).set_position(vec3f{500.0F, 0.0F, 0.0F});
    w.step();
    CHECK_FALSE(w.system<spatial_system>().voxel_ray_cast(there, candidates));
    const auto moved = w.system<spatial_system>().voxel_ray_cast(here, candidates);
    REQUIRE(moved);
    CHECK(moved->ent == cube);

    w.destroy(cube);
    w.step();
    CHECK_FALSE(w.system<spatial_system>().voxel_ray_cast(here, candidates));
}

TEST_CASE(
    "a hidden model lets the picking ray through", "[world]"
) {
    world w;
    auto& models = w.resource<vw::content::model_registry>();

    const auto front = make_cube(w, models, "front");
    const auto back  = make_cube(w, models, "back");
    w.edit<ecs::transform_component>(back).set_position(vec3f{0.0F, 0.0F, 10.0F});
    w.step();

    const spatial::ray ray{vec3f{2.0F, 2.0F, -10.0F}, vec3f{2.0F, 2.0F, 30.0F}};
    std::vector<entity> candidates;

    const auto seen = w.system<spatial_system>().voxel_ray_cast(ray, candidates);
    REQUIRE(seen.has_value());
    REQUIRE(seen->ent == front);

    w.edit<ecs::model_component>(front).visible = false;

    const auto through = w.system<spatial_system>().voxel_ray_cast(ray, candidates);
    REQUIRE(through.has_value());
    REQUIRE(through->ent == back);
}
