#include <catch2/catch_test_macros.hpp>

import std;
import vw.core;
import vw.runtime.jobs;
import vw.asset;
import vw.ecs;
import vw.world;
import vw.gfx;

using namespace vw;

TEST_CASE(
    "a pending mesh completion cannot reactivate a dormant world model", "[gfx][mesh][dormancy]"
) {
    ecs::world world;
    auto& models     = world.system<ecs::model_system>();
    const auto owner = world.create().with<ecs::transform_component>().get_entity();
    auto builder     = models.store().create_builder({8, 8, 8});
    REQUIRE(builder);
    REQUIRE(builder->fill(voxels::red[8]));
    auto dynamic = models.store().create_dynamic(std::move(*builder));
    REQUIRE(dynamic);
    const auto reference = dynamic->reference();
    REQUIRE(models.adopt(owner, models.store(), std::move(*dynamic)));
    const auto resource = models.resource(owner);
    const auto identity = resource.identity();
    const auto revision = models.read(owner).revision();
    voxel_registry voxel_types;
    std::promise<void> released;
    std::promise<void> started;
    auto gate  = released.get_future().share();
    auto begun = started.get_future();
    job_system jobs{1};
    job_group blocker{jobs};
    gfx::mesh_pool pool{voxel_types, jobs};
    using release_signal = decltype([](std::promise<void>* signal) { signal->set_value(); });
    std::unique_ptr<std::promise<void>, release_signal> unblock{&released};
    REQUIRE(jobs.submit(blocker, [gate, &started](uint32) {
        started.set_value();
        gate.wait();
    }));
    REQUIRE(begun.wait_for(std::chrono::seconds{5}) == std::future_status::ready);
    REQUIRE(pool.request_mesh(resource, nullptr));
    REQUIRE(pool.is_pending(identity));
    REQUIRE(world.deactivate(owner));
    REQUIRE(world.registry().dormant(owner));
    CHECK_FALSE(world.has<ecs::model_component>(owner));
    unblock.reset();
    pool.wait_for_generation();
    pool.process_completed(64);
    CHECK(pool.get_pending_count() == 0);
    CHECK(world.registry().dormant(owner));
    CHECK_FALSE(world.has<ecs::model_component>(owner));
    CHECK_FALSE(world.has<ecs::model_bounds_component>(owner));
    uint32 active_models = 0;
    world.for_each<ecs::model_component>([&](ecs::entity, const ecs::model_component&) {
        ++active_models;
    });
    CHECK(active_models == 0);
    CHECK(resource.valid());
    REQUIRE(world.reactivate(owner));
    CHECK(models.reference(owner) == reference);
    CHECK(models.read(owner).revision() == revision);
    CHECK(models.read(owner).get_voxel(1, 1, 1) == voxels::red[8]);
    active_models = 0;
    world.for_each<ecs::model_component>([&](ecs::entity, const ecs::model_component&) {
        ++active_models;
    });
    CHECK(active_models == 1);
}
