#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

import std;

import vw.core;
import vw.world;
import vw.world.runtime;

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
        world&, job_system& jobs, drain_report& report
    )
        : group_{jobs}, report_{&report} {
        for (uint32 index = 0; index < 64; ++index) {
            const auto submitted = jobs.submit(group_, [&report](uint32) {
                report.completed.fetch_add(1, std::memory_order_relaxed);
            });
            REQUIRE(submitted.has_value());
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
    job_group group_;
    drain_report* report_;
};

}  // namespace

TEST_CASE(
    "runtime fixed ticks advance its world and physics without graphics", "[runtime]"
) {
    runtime::engine engine{{.workers = 1}};
    auto& simulation = engine.get_world();
    REQUIRE(
        std::addressof(simulation.voxel_types()) == std::addressof(engine.get_voxel_registry())
    );
    const entity body = moving_body(simulation);
    REQUIRE(simulation.tick_count() == 0);

    for (uint32 index = 0; index < 3; ++index) {
        engine.step();
    }

    CHECK(simulation.tick_count() == 3);
    CHECK(simulation.get<transform_component>(body).get_position().x == Approx(103.0F));
    CHECK(simulation.system<physics_system>().space().body_count() == 1);
}

TEST_CASE(
    "runtime updates accumulate elapsed time without waiting for a clock", "[runtime]"
) {
    runtime::engine engine{{.workers = 1}};
    auto& simulation        = engine.get_world();
    const float32 half_tick = physics::step_clock::step_seconds * 0.5F;

    engine.update(half_tick);
    CHECK(simulation.tick_count() == 0);
    engine.update(half_tick);
    CHECK(simulation.tick_count() == 1);
    engine.update(physics::step_clock::step_seconds * 2.0F);
    CHECK(simulation.tick_count() == 3);
}

TEST_CASE(
    "runtime changes remain visible to all consumers until the iteration ends", "[runtime]"
) {
    runtime::engine engine{{.workers = 1}};
    auto& simulation    = engine.get_world();
    const entity first  = simulation.create().with<transform_component>().get_entity();
    const entity second = simulation.create().with<transform_component>().get_entity();
    simulation.edit<transform_component>(second).set_position({8.0F, 0.0F, 0.0F});
    engine.step();
    std::array<std::vector<entity>, 2> observed;

    engine.consume_changes([&](world& changed_world) {
        CHECK(std::addressof(changed_world) == std::addressof(simulation));
        for (auto& consumer : observed) {
            const auto changes = changed_world.changed<transform_component>();
            consumer.assign(changes.begin(), changes.end());
        }
    });

    CHECK(observed[0] == observed[1]);
    CHECK(std::ranges::contains(observed[0], first));
    CHECK(std::ranges::contains(observed[0], second));
    CHECK(simulation.changed<transform_component>().empty());

    simulation.edit<transform_component>(first).set_position({16.0F, 0.0F, 0.0F});
    CHECK(simulation.changed<transform_component>().empty());
    REQUIRE(std::ranges::contains(simulation.registry().requested<transform_component>(), first));
    engine.consume_changes([](world&) {});
    CHECK(simulation.changed<transform_component>().empty());
    CHECK(std::ranges::contains(simulation.registry().requested<transform_component>(), first));

    engine.step();
    CHECK(simulation.registry().requested<transform_component>().empty());
    engine.consume_changes([&](world& changed_world) {
        CHECK(std::ranges::contains(changed_world.changed<transform_component>(), first));
        CHECK(changed_world.get<transform_component>(first).get_position().x == 16.0F);
    });
    CHECK(simulation.changed<transform_component>().empty());
}

TEST_CASE(
    "runtime destroys world job groups before their worker pool", "[runtime]"
) {
    drain_report report;
    {
        runtime::engine engine{{.workers = 1}};
        engine.get_world().add_system<background_system>(
            tick_stage::react, engine.get_jobs(), report
        );
    }
    CHECK(report.destroyed);
    CHECK(report.completed_at_destruction == 64);
    CHECK(report.completed.load(std::memory_order_relaxed) == 64);
}

TEST_CASE(
    "runtime stop requests are available to a headless loop", "[runtime]"
) {
    runtime::engine engine{{.workers = 1}};
    CHECK_FALSE(engine.stop_requested());
    engine.request_stop();
    CHECK(engine.stop_requested());
    engine.request_stop();
    CHECK(engine.stop_requested());
}

TEST_CASE(
    "headless runtime installs simulation without presentation systems", "[runtime]"
) {
    runtime::engine engine{{.workers = 1}};
    engine.step();
    const auto timings = engine.get_world().get_system_timings();
    CHECK_FALSE(std::ranges::contains(timings, std::string_view{"lod"}, &system_timing::name));
    CHECK_FALSE(std::ranges::contains(timings, std::string_view{"particle"}, &system_timing::name));
    CHECK(std::ranges::contains(timings, std::string_view{"physics"}, &system_timing::name));
}
