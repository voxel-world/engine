#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

import std;

import vw.core;
import vw.world;

using namespace vw;
using namespace vw::ecs;
using Catch::Approx;

namespace {

auto moving_body(
    world& simulation
) -> entity {
    auto grid = std::make_unique<world_grid>(simulation, 8);
    grid->register_column({0, 0}, {});
    simulation.system<world_grid_system>().set_grid(std::move(grid));
    simulation.system<physics_system>().set_gravity(0.0F);

    const entity body =
        simulation.create()
            .with<transform_component>()
            .with<spatial_component>()
            .with<collider_component>()
            .with<rigid_body_component>()
            .get_entity();
    simulation.edit<transform_component>(body).set_position({100.0F, 100.0F, 100.0F});
    simulation.edit<spatial_component>(body).layer = spatial_layer::character;
    simulation.edit<collider_component>(body).set_body({4.0F, 4.0F, 4.0F}, {});
    auto& motion         = simulation.edit<rigid_body_component>(body);
    motion.gravity_scale = 0.0F;
    motion.drag          = 0.0F;
    motion.velocity      = {60.0F, 0.0F, 0.0F};
    return body;
}

struct drain_report final {
    std::atomic<uint32> completed   = 0;
    uint32 completed_at_destruction = 0;
    bool destroyed                  = false;
};

class background_system final {
public:
    static constexpr std::string_view system_name = "runtime_background";

    background_system(
        world&, task_executor& jobs, drain_report& report
    )
        : group_{jobs,
                 [&report](uint32, uint32&) {
                     report.completed.fetch_add(1, std::memory_order_relaxed);
                 }}
        , report_{&report} {
        for (uint32 index = 0; index < 64; ++index) {
            REQUIRE(group_.submit(index).has_value());
        }
    }

    ~background_system() {
        group_.close();
        report_->completed_at_destruction = report_->completed.load(std::memory_order_relaxed);
        report_->destroyed                = true;
    }

    auto update(
        float32
    ) -> void {}

private:
    task_group<uint32> group_;
    drain_report* report_;
};

}  // namespace

TEST_CASE(
    "a world advances physics without a runtime wrapper or graphics", "[world][composition]"
) {
    const voxel_catalog catalog;
    world simulation{catalog};
    REQUIRE(std::addressof(simulation.catalog()) == std::addressof(catalog));
    const entity body = moving_body(simulation);
    REQUIRE(simulation.tick_count() == 0);

    for (uint32 index = 0; index < 3; ++index) {
        simulation.step();
    }

    CHECK(simulation.tick_count() == 3);
    CHECK(simulation.get<transform_component>(body).get_position().x == Approx(103.0F));
    CHECK(simulation.system<physics_system>().space().body_count() == 1);
}

TEST_CASE(
    "world updates accumulate elapsed time without waiting for a clock", "[world][composition]"
) {
    world simulation;
    const float32 half_tick = physics::step_clock::step_seconds * 0.5F;

    simulation.update(half_tick);
    CHECK(simulation.tick_count() == 0);
    simulation.update(half_tick);
    CHECK(simulation.tick_count() == 1);
    simulation.update(physics::step_clock::step_seconds * 2.0F);
    CHECK(simulation.tick_count() == 3);
}

TEST_CASE(
    "independent world consumers observe the same completed update", "[world][composition]"
) {
    world simulation;
    const entity first  = simulation.create().with<transform_component>().get_entity();
    const entity second = simulation.create().with<transform_component>().get_entity();
    simulation.edit<transform_component>(second).set_position({8.0F, 0.0F, 0.0F});
    simulation.step();
    std::array<std::vector<entity>, 2> observed;
    for (auto& consumer : observed) {
        const auto changes = simulation.changed<transform_component>();
        consumer.assign(changes.begin(), changes.end());
    }
    CHECK(observed[0] == observed[1]);
    CHECK(std::ranges::contains(observed[0], first));
    CHECK(std::ranges::contains(observed[0], second));
    simulation.update(0.0F);
    CHECK(simulation.changed<transform_component>().empty());
}

TEST_CASE(
    "destroying a world drains its task groups and preserves an external executor",
    "[world][composition]"
) {
    drain_report report;
    {
        task_executor executor{1};
        {
            world simulation;
            simulation.add_system<background_system>(tick_stage::react, executor, report);
        }
        CHECK(report.destroyed);
        std::atomic_bool executed = false;
        task_group<uint32> remaining{
            executor,
            [&executed](uint32, uint32&) { executed.store(true, std::memory_order_relaxed); }
        };
        REQUIRE(remaining.submit(0));
        remaining.wait();
        CHECK(executed.load(std::memory_order_relaxed));
    }
    CHECK(report.destroyed);
    CHECK(report.completed_at_destruction == 64);
    CHECK(report.completed.load(std::memory_order_relaxed) == 64);
}

TEST_CASE(
    "a headless world installs simulation without presentation systems", "[world][composition]"
) {
    world simulation;
    simulation.step();
    const auto timings = simulation.get_system_timings();
    CHECK_FALSE(std::ranges::contains(timings, std::string_view{"lod"}, &system_timing::name));
    CHECK_FALSE(std::ranges::contains(timings, std::string_view{"particle"}, &system_timing::name));
    CHECK(std::ranges::contains(timings, std::string_view{"physics"}, &system_timing::name));
}

TEST_CASE(
    "world catalog dependencies reject temporary owners", "[world][ownership]"
) {
    static_assert(std::is_constructible_v<ecs::world, voxel_catalog&>);
    static_assert(std::is_constructible_v<ecs::world, const voxel_catalog&>);
    static_assert(!std::is_constructible_v<ecs::world, voxel_catalog>);
    static_assert(!std::is_constructible_v<ecs::world, const voxel_catalog&&>);
    static_assert(!std::is_constructible_v<ecs::world, voxel_catalog, ecs::collision_catalog>);
    static_assert(
        !std::is_constructible_v<ecs::world, const voxel_catalog&&, ecs::collision_catalog>
    );
    CHECK(std::is_default_constructible_v<ecs::world>);
}
