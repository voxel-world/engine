#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

import std;
import vw.core;
import vw.asset;
import vw.ecs;
import vw.physics;
import vw.world;

using namespace vw;
using namespace vw::ecs;
using Catch::Approx;

namespace {

constexpr float32 moving_tick = 1.0F / 60.0F;

enum class moving_kind : uint8 { rigid, walker, loose };

struct unparkable_state {
    unparkable_state()                        = default;
    unparkable_state(const unparkable_state&) = delete;
    unparkable_state(unparkable_state&&) noexcept(false) {}
};

class moving_scene {
public:
    moving_scene() {
        auto made = std::make_unique<world_grid>(w, 8);
        grid      = made.get();
        w.system<world_grid_system>().set_grid(std::move(made));
        load(0);
        physics().set_gravity(0.0F);
    }

    auto load(
        int32 x
    ) -> void {
        grid->register_column({x, 0}, {});
    }

    auto physics() -> physics_system& {
        return w.system<physics_system>();
    }

    auto node(
        vec3f position = {128.0F, 128.0F, 128.0F}
    ) -> entity {
        const entity made =
            w.create().with<hierarchy_component>().with<transform_component>().get_entity();
        w.edit<transform_component>(made).set_position(position);
        return made;
    }

    auto body(
        vec3f position   = {128.0F, 128.0F, 128.0F},
        moving_kind kind = moving_kind::loose,
        vec3f size       = {8.0F, 8.0F, 8.0F}
    ) -> entity {
        const entity made = fixed(position, size);
        w.modify(made).with<rigid_body_component>();
        auto& rb         = w.edit<rigid_body_component>(made);
        rb.gravity_scale = 0.0F;
        rb.drag          = 0.0F;
        if (kind == moving_kind::loose) {
            w.modify(made).with<loose_body_component>();
        } else if (kind == moving_kind::walker) {
            w.modify(made).with<walker_gait_component>();
            w.edit<walker_gait_component>(made).gait.leg_voxels = 0.0F;
        }
        return made;
    }

    auto fixed(
        vec3f position, vec3f size
    ) -> entity {
        const entity made = node(position);
        w.modify(made).with<spatial_component>().with<collider_component>();
        w.edit<spatial_component>(made).layer = spatial_layer::character;
        auto& collider                        = w.edit<collider_component>(made);
        collider.set_body(size, {});
        collider.collides_with = spatial_layer::solid | spatial_layer::character;
        return made;
    }

    auto part(
        entity parent
    ) -> entity {
        const entity made = node({16.0F, 0.0F, 0.0F});
        w.system<hierarchy_system>().set_parent(made, parent);
        return made;
    }

    auto tick(
        uint32 count = 1
    ) -> void {
        for (uint32 index = 0; index < count; ++index) {
            physics().update(moving_tick);
            w.system<transform_system>().update(moving_tick);
            w.system<spatial_system>().update(moving_tick);
        }
    }

    auto position(
        entity owner
    ) -> vec3f {
        return w.get<transform_component>(owner).get_position();
    }

    auto state(
        entity owner
    ) -> physics::body_state {
        const auto saved = physics().space().capture(physics().body_of(owner));
        REQUIRE(saved);
        return *saved;
    }

    auto drive(
        entity owner, entity carrier, vec3f center
    ) -> void {
        physics().drive_box(
            owner,
            0,
            {.center = center, .half = {1.0F, 1.0F, 1.0F}},
            spatial_layer::character,
            carrier
        );
    }

    auto driven(
        entity owner
    ) -> physics::body_id {
        const auto& space = physics().space();
        for (const auto body : all_bodies()) {
            if (physics_system::owner_entity(space.owner_of(body)) == owner &&
                space.motion_of(body) == physics::body_motion::driven) {
                return body;
            }
        }
        return {};
    }

    auto all_bodies() -> std::vector<physics::body_id> {
        std::vector<physics::body_id> result;
        static_cast<void>(physics().space().overlap(
            nullptr,
            physics::upright_box({-4096.0F, -4096.0F, -4096.0F}, {4096.0F, 4096.0F, 4096.0F}),
            physics::every_layer,
            result
        ));
        return result;
    }

    auto spatial_owners() -> std::vector<entity> {
        std::vector<entity> result;
        w.system<spatial_system>().query_all(
            spatial::aabb{{-4096.0F, -4096.0F, -4096.0F}, {4096.0F, 4096.0F, 4096.0F}}, result
        );
        return result;
    }

    auto floor(
        bool solid
    ) -> void {
        auto edit = grid->begin_edit();
        REQUIRE(edit);
        REQUIRE(
            edit->fill_voxels({14, 15, 14}, {18, 15, 18}, solid ? voxels::gray[8] : voxels::air)
        );
        const auto committed = edit->commit();
        REQUIRE(committed);
        CHECK(committed->voxels == 25);
        CHECK(grid->get_voxel({128, 120, 128}).is_empty() == !solid);
    }

    world w;
    world_grid* grid = nullptr;
};

}  // namespace

TEST_CASE(
    "moving world dormancy separates captured physical motion from pending logical edits",
    "[world][dormancy][physics]"
) {
    moving_scene scene;
    const entity owner   = scene.body();
    const entity control = scene.body({320.0F, 128.0F, 128.0F}, moving_kind::rigid);
    scene.w.edit<rigid_body_component>(owner).velocity   = {12.0F, 3.0F, 0.0F};
    scene.w.edit<loose_body_component>(owner).spin       = {0.0F, 0.2F, 0.0F};
    scene.w.edit<rigid_body_component>(control).velocity = {6.0F, 0.0F, 0.0F};
    scene.tick();
    const auto prior_id                            = scene.physics().body_of(owner);
    const auto prior                               = scene.state(owner);
    auto& logical                                  = scene.w.edit<rigid_body_component>(owner);
    logical.velocity                               = {20.0F, 5.0F, 0.0F};
    logical.impulse                                = {7.0F, 0.0F, 0.0F};
    scene.w.edit<loose_body_component>(owner).spin = {0.0F, 0.7F, 0.0F};
    const vec3f position                           = scene.position(owner);
    const float32 control_before                   = scene.position(control).x;
    REQUIRE(scene.w.deactivate(owner));
    CHECK_FALSE(scene.physics().space().contains(prior_id));
    CHECK_FALSE(std::ranges::contains(scene.spatial_owners(), owner));
    scene.tick(30);
    CHECK(scene.position(control).x > control_before + 2.0F);
    REQUIRE(scene.w.reactivate(owner));
    const auto restored = scene.state(owner);
    CHECK(scene.physics().body_of(owner) != prior_id);
    CHECK(restored.description.box.center == prior.description.box.center);
    CHECK(restored.velocity == prior.velocity);
    CHECK(restored.spin == prior.spin);
    CHECK(scene.position(owner) == position);
    CHECK(scene.w.get<rigid_body_component>(owner).velocity == vec3f{20.0F, 5.0F, 0.0F});
    CHECK(scene.w.get<rigid_body_component>(owner).impulse == vec3f{7.0F, 0.0F, 0.0F});
    CHECK(scene.w.get<loose_body_component>(owner).spin == vec3f{0.0F, 0.7F, 0.0F});
    scene.tick();
    CHECK(scene.w.get<rigid_body_component>(owner).velocity.x == Approx(27.0F).margin(0.01F));
    CHECK(scene.w.get<rigid_body_component>(owner).impulse == vec3f{});
    CHECK(scene.position(owner).x == Approx(position.x + 27.0F * moving_tick).margin(0.01F));
    scene.tick();
    CHECK(scene.w.get<rigid_body_component>(owner).velocity.x == Approx(27.0F).margin(0.01F));
}

TEST_CASE(
    "physical only blast motion survives recovery until the first unfrozen synchronization",
    "[world][dormancy][physics]"
) {
    moving_scene scene;
    const entity owner = scene.body();
    scene.tick();
    const vec3f before = scene.position(owner);
    scene.physics().push_around(before - vec3f{8.0F, 0.0F, 0.0F}, 32.0F, 40.0F);
    const vec3f blast = scene.state(owner).velocity;
    REQUIRE(blast.x > 20.0F);
    REQUIRE(scene.w.get<rigid_body_component>(owner).velocity == vec3f{});
    REQUIRE(scene.w.deactivate(owner));
    bool unknown = false;
    SECTION("known recovery") {}
    SECTION("cold unknown recovery waits for terrain") {
        unknown = true;
        scene.grid->unload_column({0, 0});
    }
    REQUIRE(scene.w.reactivate(owner));
    if (unknown) {
        REQUIRE(scene.state(owner).frozen);
        CHECK(scene.state(owner).velocity == vec3f{});
        scene.tick(10);
        CHECK(scene.position(owner) == before);
        CHECK(scene.w.get<rigid_body_component>(owner).velocity == vec3f{});
        scene.load(0);
    } else {
        CHECK(scene.state(owner).velocity == blast);
    }
    scene.tick();
    CHECK_FALSE(scene.state(owner).frozen);
    CHECK(scene.state(owner).velocity.x == Approx(blast.x).margin(0.01F));
    CHECK(scene.position(owner).x == Approx(before.x + blast.x * moving_tick).margin(0.01F));
    scene.tick();
    CHECK(scene.state(owner).velocity.x == Approx(blast.x).margin(0.01F));
}

TEST_CASE(
    "saved physical blast motion participates in the cold swept region gate",
    "[world][dormancy][physics]"
) {
    moving_scene scene;
    const entity owner = scene.body({494.0F, 128.0F, 128.0F});
    scene.tick();
    REQUIRE_FALSE(scene.state(owner).frozen);
    REQUIRE_FALSE(scene.grid->has_column({1, 0}));
    const vec3f before = scene.position(owner);
    scene.physics().push_around(before - vec3f{8.0F, 0.0F, 0.0F}, 32.0F, 1800.0F);
    const vec3f blast = scene.state(owner).velocity;
    REQUIRE(blast.x > 1000.0F);
    REQUIRE(before.x + blast.x * moving_tick > 512.0F);
    REQUIRE(scene.w.get<rigid_body_component>(owner).velocity == vec3f{});
    REQUIRE(scene.w.deactivate(owner));
    REQUIRE(scene.w.reactivate(owner));
    CHECK(scene.state(owner).frozen);
    CHECK(scene.state(owner).velocity == vec3f{});
    scene.tick(3);
    CHECK(scene.state(owner).frozen);
    CHECK(scene.position(owner) == before);
    CHECK(scene.w.get<rigid_body_component>(owner).velocity == vec3f{});
    scene.load(1);
    scene.tick();
    CHECK_FALSE(scene.state(owner).frozen);
    CHECK(scene.state(owner).velocity.x == Approx(blast.x).margin(0.01F));
    CHECK(scene.position(owner).x == Approx(before.x + blast.x * moving_tick).margin(0.03F));
}

TEST_CASE(
    "moving dormancy preserves unfinished sleep time without counting dormant ticks",
    "[world][dormancy][physics]"
) {
    moving_scene scene;
    moving_scene reference;
    scene.physics().solver_tuning().sleep_seconds     = 1.0F;
    reference.physics().solver_tuning().sleep_seconds = 1.0F;
    const entity owner                                = scene.body();
    const entity twin                                 = reference.body();
    const entity control = scene.body({320.0F, 128.0F, 128.0F}, moving_kind::rigid);
    scene.w.edit<rigid_body_component>(control).velocity = {6.0F, 0.0F, 0.0F};
    scene.tick(40);
    reference.tick(40);
    const auto before = scene.state(owner);
    REQUIRE_FALSE(before.asleep);
    REQUIRE(before.still_seconds > 0.5F);
    const float32 control_before = scene.position(control).x;
    REQUIRE(scene.w.deactivate(owner));
    scene.tick(120);
    CHECK(scene.position(control).x > control_before + 10.0F);
    REQUIRE(scene.w.reactivate(owner));
    const auto resumed = scene.state(owner);
    CHECK_FALSE(resumed.asleep);
    CHECK(resumed.still_seconds == before.still_seconds);
    const entity fresh = scene.body({256.0F, 128.0F, 128.0F});
    for (uint32 tick = 0; tick < 24; ++tick) {
        scene.tick();
        reference.tick();
        CHECK(scene.state(owner).asleep == reference.state(twin).asleep);
    }
    CHECK(scene.state(owner).asleep);
    CHECK_FALSE(scene.state(fresh).asleep);
}

TEST_CASE(
    "unchanged and distant contexts preserve a sleeping physical snapshot",
    "[world][dormancy][physics]"
) {
    moving_scene scene;
    scene.load(2);
    const entity owner = scene.body();
    scene.tick(60);
    const auto before = scene.state(owner);
    REQUIRE(before.asleep);
    REQUIRE(scene.w.deactivate(owner));
    SECTION("no surrounding changes") {}
    SECTION("a distant terrain edit and advanced global occupancy cursor") {
        auto edit = scene.grid->begin_edit();
        REQUIRE(edit);
        REQUIRE(edit->set_voxel({144, 15, 16}, voxels::gray[8]));
        REQUIRE(edit->commit());
        REQUIRE_FALSE(scene.grid->get_voxel({1152, 120, 128}).is_empty());
        scene.tick();
    }
    SECTION("a distant new physical body") {
        scene.body({1280.0F, 128.0F, 128.0F}, moving_kind::rigid);
        scene.tick();
    }
    REQUIRE(scene.w.reactivate(owner));
    const auto restored = scene.state(owner);
    CHECK(restored.asleep);
    CHECK(restored.still_seconds == before.still_seconds);
    CHECK(restored.velocity == before.velocity);
    CHECK(restored.spin == before.spin);
    scene.tick();
    CHECK(scene.state(owner).asleep);
}

TEST_CASE(
    "terrain edits wake a dormant sleeper even after another physics tick consumes the journal",
    "[world][dormancy][physics]"
) {
    moving_scene scene;
    scene.floor(true);
    scene.physics().set_gravity(-300.0F);
    const entity owner                                      = scene.body({128.0F, 132.0F, 128.0F});
    scene.w.edit<rigid_body_component>(owner).gravity_scale = 1.0F;
    scene.tick(120);
    REQUIRE(scene.state(owner).asleep);
    REQUIRE(scene.state(owner).supported);
    const float32 height = scene.position(owner).y;
    SECTION("the support edit precedes capture without a physics wake pass") {
        scene.floor(false);
        REQUIRE(scene.w.deactivate(owner));
    }
    SECTION("the support edit happens after capture") {
        REQUIRE(scene.w.deactivate(owner));
        scene.floor(false);
    }
    SECTION("a replacement air grid precedes capture without a physics wake pass") {
        auto replacement = std::make_unique<world_grid>(scene.w, 8);
        replacement->register_column({0, 0}, {});
        scene.grid = replacement.get();
        scene.w.system<world_grid_system>().set_grid(std::move(replacement));
        REQUIRE(scene.w.deactivate(owner));
    }
    const entity control = scene.body({320.0F, 128.0F, 128.0F}, moving_kind::rigid);
    scene.w.edit<rigid_body_component>(control).velocity = {6.0F, 0.0F, 0.0F};
    scene.tick(3);
    REQUIRE(scene.position(control).x > 320.0F);
    REQUIRE(scene.w.reactivate(owner));
    CHECK_FALSE(scene.state(owner).asleep);
    CHECK_FALSE(scene.state(owner).supported);
    scene.tick(6);
    CHECK(scene.position(owner).y < height - 0.1F);
}

TEST_CASE(
    "cold unknown recovery retains pending loose motion until actual thaw",
    "[world][dormancy][physics]"
) {
    moving_scene scene;
    const entity owner                                 = scene.body();
    scene.w.edit<rigid_body_component>(owner).velocity = {12.0F, 0.0F, 0.0F};
    scene.w.edit<loose_body_component>(owner).spin     = {0.0F, 0.2F, 0.0F};
    scene.tick();
    const vec3f position                               = scene.position(owner);
    scene.w.edit<rigid_body_component>(owner).velocity = {20.0F, 0.0F, 0.0F};
    scene.w.edit<rigid_body_component>(owner).impulse  = {7.0F, 0.0F, 0.0F};
    scene.w.edit<loose_body_component>(owner).spin     = {0.0F, 0.7F, 0.0F};
    REQUIRE(scene.w.deactivate(owner));
    scene.grid->unload_column({0, 0});
    REQUIRE(scene.w.reactivate(owner));
    CHECK(scene.state(owner).frozen);
    CHECK(scene.state(owner).velocity == vec3f{});
    CHECK(scene.state(owner).spin == vec3f{});
    scene.tick(10);
    CHECK(scene.position(owner) == position);
    CHECK(scene.w.get<rigid_body_component>(owner).velocity == vec3f{20.0F, 0.0F, 0.0F});
    CHECK(scene.w.get<rigid_body_component>(owner).impulse == vec3f{7.0F, 0.0F, 0.0F});
    CHECK(scene.w.get<loose_body_component>(owner).spin == vec3f{0.0F, 0.7F, 0.0F});
    scene.load(0);
    scene.tick();
    CHECK_FALSE(scene.state(owner).frozen);
    CHECK(scene.w.get<rigid_body_component>(owner).velocity.x == Approx(27.0F).margin(0.01F));
    CHECK(scene.w.get<rigid_body_component>(owner).impulse == vec3f{});
    CHECK(scene.position(owner).x == Approx(position.x + 27.0F * moving_tick).margin(0.01F));
    CHECK(scene.state(owner).spin.y > 0.5F);
}

TEST_CASE(
    "cold recovery gates an authored pose that changed after the last physical frame",
    "[world][dormancy][physics]"
) {
    moving_scene scene;
    const entity owner = scene.body();
    scene.tick();
    const auto accepted = scene.state(owner).description.box;
    const vec3f authored{768.0F, 128.0F, 128.0F};
    scene.w.edit<transform_component>(owner).set_position(authored);
    scene.w.edit<rigid_body_component>(owner).velocity = {12.0F, 0.0F, 0.0F};
    REQUIRE_FALSE(scene.grid->has_column({1, 0}));
    REQUIRE(scene.w.deactivate(owner));
    REQUIRE(scene.w.reactivate(owner));
    CHECK(scene.state(owner).description.box.center == accepted.center);
    CHECK(scene.state(owner).description.box.axes == accepted.axes);
    CHECK(scene.position(owner) == authored);
    CHECK(scene.state(owner).frozen);
    CHECK(scene.state(owner).velocity == vec3f{});
    CHECK(scene.state(owner).spin == vec3f{});
    scene.tick(3);
    CHECK(scene.state(owner).frozen);
    CHECK(scene.position(owner) == authored);
    CHECK(scene.w.get<rigid_body_component>(owner).velocity == vec3f{12.0F, 0.0F, 0.0F});
    scene.load(1);
    scene.tick();
    CHECK_FALSE(scene.state(owner).frozen);
    CHECK(scene.position(owner).x == Approx(authored.x + 12.0F * moving_tick).margin(0.01F));
}

TEST_CASE(
    "a terrain wake request survives cold unknown recovery until the sleeper can simulate",
    "[world][dormancy][physics]"
) {
    moving_scene scene;
    scene.floor(true);
    scene.physics().set_gravity(-300.0F);
    const entity owner                                      = scene.body({128.0F, 132.0F, 128.0F});
    scene.w.edit<rigid_body_component>(owner).gravity_scale = 1.0F;
    scene.tick(120);
    REQUIRE(scene.state(owner).asleep);
    const float32 height = scene.position(owner).y;
    REQUIRE(scene.w.deactivate(owner));
    scene.floor(false);
    scene.tick();
    scene.grid->unload_column({0, 0});
    REQUIRE(scene.w.reactivate(owner));
    REQUIRE(scene.state(owner).frozen);
    scene.tick(5);
    CHECK(scene.position(owner).y == Approx(height));
    scene.load(0);
    scene.tick(6);
    CHECK_FALSE(scene.state(owner).frozen);
    CHECK_FALSE(scene.state(owner).asleep);
    CHECK(scene.position(owner).y < height - 0.1F);
}

TEST_CASE(
    "deleting and recycling an external support cannot restore a stale sleeping contact",
    "[world][dormancy][physics]"
) {
    moving_scene scene;
    scene.physics().set_gravity(-300.0F);
    const entity platform = scene.fixed({128.0F, 124.0F, 128.0F}, {32.0F, 8.0F, 32.0F});
    const entity owner    = scene.body({128.0F, 132.1F, 128.0F});
    scene.w.edit<rigid_body_component>(owner).gravity_scale = 1.0F;
    scene.tick(120);
    REQUIRE(scene.state(owner).asleep);
    REQUIRE(scene.state(owner).supported);
    const auto platform_body = scene.physics().body_of(platform);
    const float32 height     = scene.position(owner).y;
    REQUIRE(scene.w.deactivate(owner));
    scene.w.destroy(platform);
    const entity replacement = scene.fixed({320.0F, 124.0F, 128.0F}, {32.0F, 8.0F, 32.0F});
    REQUIRE(replacement.index == platform.index);
    REQUIRE(replacement.generation != platform.generation);
    scene.tick();
    CHECK_FALSE(scene.physics().space().contains(platform_body));
    REQUIRE(scene.w.reactivate(owner));
    CHECK_FALSE(scene.state(owner).asleep);
    CHECK_FALSE(scene.state(owner).supported);
    scene.tick(6);
    CHECK(scene.position(owner).y < height - 0.1F);
}

TEST_CASE(
    "support removal wakes external sleepers only after a successful park",
    "[world][dormancy][physics]"
) {
    moving_scene scene;
    scene.floor(true);
    scene.physics().set_gravity(-300.0F);
    const entity lower                                      = scene.body({128.0F, 132.0F, 128.0F});
    const entity upper                                      = scene.body({128.0F, 140.1F, 128.0F});
    const entity part                                       = scene.part(lower);
    scene.w.edit<rigid_body_component>(lower).gravity_scale = 1.0F;
    scene.w.edit<rigid_body_component>(upper).gravity_scale = 1.0F;
    scene.tick(240);
    REQUIRE(scene.state(lower).asleep);
    REQUIRE(scene.state(upper).asleep);
    scene.w.modify(part).with<unparkable_state>();
    const auto rejected = scene.w.deactivate(lower);
    REQUIRE_FALSE(rejected);
    CHECK(rejected.error() == world_dormancy_error::unsupported_component);
    CHECK(scene.state(lower).asleep);
    CHECK(scene.state(upper).asleep);
    scene.w.modify(part).without<unparkable_state>();
    REQUIRE(scene.w.deactivate(lower));
    CHECK_FALSE(scene.state(upper).asleep);
    REQUIRE(scene.w.reactivate(lower));
    CHECK(scene.state(lower).asleep);
    const float32 upper_height = scene.position(upper).y;
    REQUIRE(scene.w.deactivate(lower));
    scene.tick(6);
    CHECK(scene.position(upper).y < upper_height - 0.1F);
}

TEST_CASE(
    "walker parts resume without ghost motion and then return to normal driven aging",
    "[world][dormancy][physics]"
) {
    moving_scene scene;
    const entity root = scene.body({256.0F, 128.0F, 128.0F}, moving_kind::walker);
    const entity part = scene.part(root);
    scene.tick();
    scene.drive(part, root, {272.0F, 128.0F, 128.0F});
    scene.tick();
    scene.drive(part, root, {276.0F, 128.0F, 128.0F});
    const auto old_part = scene.driven(part);
    REQUIRE(old_part.is_valid());
    REQUIRE(scene.physics().space().velocity_of(old_part).x > 0.0F);
    const entity nearby =
        scene.body({280.1F, 128.0F, 128.0F}, moving_kind::loose, {4.0F, 4.0F, 4.0F});
    const float32 nearby_x = scene.position(nearby).x;
    REQUIRE(scene.w.deactivate(root));
    CHECK_FALSE(scene.physics().space().contains(old_part));
    REQUIRE(scene.w.reactivate(root));
    const auto restored_part = scene.driven(part);
    REQUIRE(restored_part.is_valid());
    CHECK(restored_part != old_part);
    CHECK(scene.physics().space().box_of(restored_part).center == vec3f{276.0F, 128.0F, 128.0F});
    CHECK(scene.physics().space().velocity_of(restored_part) == vec3f{});
    CHECK(scene.physics().space().spin_of(restored_part) == vec3f{});
    scene.tick();
    REQUIRE(scene.physics().space().contains(restored_part));
    CHECK(scene.position(nearby).x == Approx(nearby_x).margin(0.01F));
    scene.drive(part, root, {280.0F, 128.0F, 128.0F});
    CHECK(scene.physics().space().velocity_of(restored_part) == vec3f{});
    scene.drive(part, root, {284.0F, 128.0F, 128.0F});
    CHECK(scene.physics().space().velocity_of(restored_part).x > 0.0F);
    scene.tick();
    CHECK(scene.physics().space().contains(restored_part));
    scene.tick();
    CHECK_FALSE(scene.physics().space().contains(restored_part));
}

TEST_CASE(
    "pending unknown driven frames survive dormancy with or without an accepted shape",
    "[world][dormancy][physics]"
) {
    moving_scene scene;
    const entity root = scene.body({256.0F, 128.0F, 128.0F}, moving_kind::walker);
    const entity part = scene.part(root);
    bool accepted     = false;
    SECTION("a prior accepted frame exists") {
        accepted = true;
    }
    SECTION("only an unknown proposed frame exists") {}
    scene.tick();
    if (accepted) {
        scene.drive(part, root, {272.0F, 128.0F, 128.0F});
    }
    scene.drive(part, root, {768.0F, 128.0F, 128.0F});
    CHECK(scene.driven(part).is_valid() == accepted);
    REQUIRE(scene.w.deactivate(root));
    REQUIRE(scene.w.reactivate(root));
    REQUIRE(scene.state(root).frozen);
    scene.tick();
    CHECK(scene.state(root).frozen);
    if (accepted) {
        const auto prior = scene.driven(part);
        REQUIRE(prior.is_valid());
        CHECK(scene.physics().space().box_of(prior).center == vec3f{272.0F, 128.0F, 128.0F});
        CHECK(scene.physics().space().velocity_of(prior) == vec3f{});
    }
    scene.load(1);
    scene.drive(part, root, {768.0F, 128.0F, 128.0F});
    scene.tick();
    REQUIRE_FALSE(scene.state(root).frozen);
    const auto body = scene.driven(part);
    REQUIRE(body.is_valid());
    CHECK(scene.physics().space().box_of(body).center == vec3f{768.0F, 128.0F, 128.0F});
    scene.drive(part, root, {772.0F, 128.0F, 128.0F});
    CHECK(scene.physics().space().velocity_of(body) == vec3f{});
    scene.drive(part, root, {776.0F, 128.0F, 128.0F});
    CHECK(scene.physics().space().velocity_of(body).x > 0.0F);
}

TEST_CASE(
    "simulation owner closure rejects both directions even before a driven body exists",
    "[world][dormancy][physics]"
) {
    moving_scene scene;
    const entity root    = scene.body({128.0F, 128.0F, 128.0F}, moving_kind::rigid);
    const entity outside = scene.body({320.0F, 128.0F, 128.0F}, moving_kind::rigid);
    bool owner_inside    = false;
    bool unknown         = false;
    SECTION("inside physical owner and outside simulation owner accepted") {
        owner_inside = true;
    }
    SECTION("outside physical owner and inside simulation owner accepted") {}
    SECTION("inside physical owner and outside simulation owner pending unknown") {
        owner_inside = true;
        unknown      = true;
    }
    SECTION("outside physical owner and inside simulation owner pending unknown") {
        unknown = true;
    }
    const entity part = scene.part(owner_inside ? root : outside);
    scene.tick();
    scene.drive(part, owner_inside ? outside : root, {unknown ? 768.0F : 256.0F, 128.0F, 128.0F});
    CHECK(scene.driven(part).is_valid() == !unknown);
    const auto prior_root    = scene.physics().body_of(root);
    const auto prior_outside = scene.physics().body_of(outside);
    const auto count         = scene.physics().space().body_count();
    const auto result        = scene.w.deactivate(root);
    REQUIRE_FALSE(result);
    CHECK(result.error() == world_dormancy_error::external_reference);
    CHECK(scene.w.registry().alive(root));
    CHECK(scene.w.registry().alive(outside));
    CHECK(scene.physics().space().contains(prior_root));
    CHECK(scene.physics().space().contains(prior_outside));
    CHECK(scene.physics().space().body_count() == count);
}

TEST_CASE(
    "moving units can be parked before their first physical body is created",
    "[world][dormancy][physics]"
) {
    moving_scene scene;
    bool loose = false;
    SECTION("rigid motion retains impulses according to its drag") {}
    SECTION("loose motion consumes its impulse at synchronization") {
        loose = true;
    }
    const entity owner =
        scene.body({128.0F, 128.0F, 128.0F}, loose ? moving_kind::loose : moving_kind::rigid);
    scene.w.edit<rigid_body_component>(owner).velocity = {12.0F, 0.0F, 0.0F};
    scene.w.edit<rigid_body_component>(owner).impulse  = {3.0F, 0.0F, 0.0F};
    REQUIRE_FALSE(scene.physics().space().contains(scene.physics().body_of(owner)));
    REQUIRE(scene.w.deactivate(owner));
    scene.tick(30);
    REQUIRE(scene.w.reactivate(owner));
    CHECK(scene.w.get<rigid_body_component>(owner).impulse == vec3f{3.0F, 0.0F, 0.0F});
    scene.tick();
    CHECK(scene.position(owner).x == Approx(128.25F).margin(0.01F));
    CHECK(scene.w.get<rigid_body_component>(owner).velocity.x == Approx(15.0F));
    CHECK(
        scene.w.get<rigid_body_component>(owner).impulse ==
        (loose ? vec3f{} : vec3f{3.0F, 0.0F, 0.0F})
    );
    scene.tick();
    CHECK(scene.w.get<rigid_body_component>(owner).velocity.x == Approx(loose ? 15.0F : 18.0F));
}

TEST_CASE(
    "query only driven units retain no grid compatibility through dormancy",
    "[world][dormancy][physics]"
) {
    world w;
    auto& simulation   = w.system<physics_system>();
    const entity owner = w.create().with<transform_component>().get_entity();
    simulation.drive_box(
        owner,
        0,
        {.center = {128.0F, 128.0F, 128.0F}, .half = {2.0F, 2.0F, 2.0F}},
        spatial_layer::character
    );
    REQUIRE(simulation.space().body_count() == 1);
    REQUIRE(w.deactivate(owner));
    CHECK(simulation.space().body_count() == 0);
    REQUIRE(w.reactivate(owner));
    CHECK(simulation.space().body_count() == 1);
    std::vector<physics::body_id> hits;
    static_cast<void>(simulation.space().overlap(
        nullptr,
        physics::upright_box({100.0F, 100.0F, 100.0F}, {200.0F, 200.0F, 200.0F}),
        physics::every_layer,
        hits
    ));
    REQUIRE(hits.size() == 1);
    CHECK(simulation.space().velocity_of(hits.front()) == vec3f{});
    simulation.drive_box(
        owner,
        0,
        {.center = {144.0F, 128.0F, 128.0F}, .half = {2.0F, 2.0F, 2.0F}},
        spatial_layer::character
    );
    CHECK(simulation.space().box_of(hits.front()).center == vec3f{144.0F, 128.0F, 128.0F});
    CHECK(physics_system::owner_entity(simulation.space().owner_of(hits.front())) == owner);
}

TEST_CASE(
    "destroying a dormant moving member discards old body and driven identities",
    "[world][dormancy][physics]"
) {
    moving_scene scene;
    const entity root     = scene.body({128.0F, 128.0F, 128.0F}, moving_kind::walker);
    const entity part     = scene.part(root);
    const entity neighbor = scene.body({320.0F, 128.0F, 128.0F});
    scene.tick();
    scene.drive(part, root, {144.0F, 128.0F, 128.0F});
    const auto old_root      = scene.physics().body_of(root);
    const auto old_part      = scene.driven(part);
    const auto neighbor_body = scene.physics().body_of(neighbor);
    REQUIRE(old_part.is_valid());
    REQUIRE(scene.w.deactivate(root));
    scene.w.destroy(part);
    CHECK_FALSE(scene.w.registry().exists(root));
    CHECK_FALSE(scene.w.registry().exists(part));
    CHECK_FALSE(scene.physics().space().capture(old_root));
    CHECK_FALSE(scene.physics().space().capture(old_part));
    CHECK(scene.physics().space().contains(neighbor_body));
    const auto replacements = scene.w.registry().batch_create(2);
    for (const entity replacement : replacements) {
        CHECK_FALSE(scene.w.has<rigid_body_component>(replacement));
        CHECK_FALSE(scene.w.has<loose_body_component>(replacement));
        CHECK_FALSE(scene.w.has<collider_component>(replacement));
    }
    const auto stale = scene.w.reactivate(root);
    REQUIRE_FALSE(stale);
    CHECK(stale.error() == world_dormancy_error::invalid_entity);
    scene.tick();
    CHECK(scene.physics().space().body_count() == 1);
    CHECK(scene.physics().space().contains(neighbor_body));
}
