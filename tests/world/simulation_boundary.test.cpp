#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

import std;
import vw.core;
import vw.ecs;
import vw.physics;
import vw.world;

using namespace vw;
using namespace vw::ecs;
using Catch::Approx;

namespace {

constexpr float32 boundary_tick = 1.0F / 60.0F;
constexpr int32 boundary_units  = 8;

enum class boundary_body : uint8 { rigid, walker, loose };

class boundary_world {
public:
    boundary_world() {
        auto made = std::make_unique<world_grid>(w, boundary_units);
        grid_     = made.get();
        w.system<world_grid_system>().set_grid(std::move(made));
        physics().set_gravity(0.0F);
    }

    auto load(
        int32 x, int32 z = 0
    ) -> void {
        grid_->register_column({x, z}, {});
    }

    auto load_rectangle(
        int32 low_x, int32 high_x, int32 low_z = -1, int32 high_z = 1
    ) -> void {
        for (int32 x = low_x; x <= high_x; ++x) {
            for (int32 z = low_z; z <= high_z; ++z) {
                load(x, z);
            }
        }
    }

    auto grid() -> world_grid& {
        return *grid_;
    }

    auto physics() -> physics_system& {
        return w.system<physics_system>();
    }

    auto make_body(
        vec3f position, boundary_body kind = boundary_body::rigid, vec3f size = {4.0F, 4.0F, 4.0F}
    ) -> entity {
        const entity made =
            w.create()
                .with<transform_component>()
                .with<spatial_component>()
                .with<collider_component>()
                .with<rigid_body_component>()
                .get_entity();
        w.edit<transform_component>(made).set_position(position);
        w.edit<spatial_component>(made).layer = spatial_layer::character;
        auto& collider                        = w.edit<collider_component>(made);
        collider.set_body(size, {});
        collider.collides_with = spatial_layer::solid | spatial_layer::character;
        auto& moving           = w.edit<rigid_body_component>(made);
        moving.gravity_scale   = 0.0F;
        moving.drag            = 0.0F;
        if (kind == boundary_body::walker) {
            w.modify(made).with<walker_gait_component>();
            w.edit<walker_gait_component>(made).gait.leg_voxels = 0.0F;
        } else if (kind == boundary_body::loose) {
            w.modify(made).with<loose_body_component>();
        }
        return made;
    }

    auto viewer(
        vec3i column, uint32 distance = 1
    ) -> entity {
        const entity made = w.create().with<world_view_component>().get_entity();
        w.edit<world_view_component>(made).view_distance = distance;
        w.registry().add(made, viewer_chunk_component{.chunk_coord = column});
        return made;
    }

    auto view_at(
        entity viewer, vec3i column
    ) -> void {
        w.registry().get<viewer_chunk_component>(viewer).chunk_coord = column;
    }

    auto step(
        uint32 count = 1
    ) -> void {
        for (uint32 index = 0; index < count; ++index) {
            physics().update(boundary_tick);
        }
    }

    auto position(
        entity owner
    ) const -> vec3f {
        return w.get<transform_component>(owner).get_position();
    }

    auto frozen(
        entity owner
    ) const -> bool {
        return w.get<rigid_body_state_component>(owner).frozen;
    }

    auto part() -> entity {
        return w.create().with<transform_component>().get_entity();
    }

    auto drive(
        entity part, entity carrier, vec3f centre, std::size_t slot = 0
    ) -> void {
        physics().drive_box(
            part,
            slot,
            {.center = centre, .half = {1.0F, 1.0F, 1.0F}},
            spatial_layer::character,
            carrier
        );
    }

    auto driven_body(
        entity owner
    ) const -> physics::body_id {
        std::vector<physics::body_id> found;
        const auto& space = w.system<physics_system>().space();
        static_cast<void>(space.overlap(
            nullptr,
            physics::upright_box({-8192.0F, -8192.0F, -8192.0F}, {8192.0F, 8192.0F, 8192.0F}),
            physics::every_layer,
            found
        ));
        const auto held = std::ranges::find_if(found, [&](physics::body_id body) {
            return physics_system::owner_entity(space.owner_of(body)) == owner &&
                space.motion_of(body) == physics::body_motion::driven;
        });
        return held != found.end() ? *held : physics::body_id{};
    }

    world w;

private:
    world_grid* grid_ = nullptr;
};

}  // namespace

TEST_CASE(
    "driven query boxes publish and change pose without a world grid",
    "[world][physics][simulation_boundary]"
) {
    world stand;
    auto& simulation = stand.system<physics_system>();
    REQUIRE(stand.system<world_grid_system>().grid() == nullptr);
    const entity part = stand.create().with<transform_component>().get_entity();
    const physics::oriented_box first{
        .center = {100.0F, 100.0F, 100.0F}, .half = {2.0F, 2.0F, 2.0F}
    };
    simulation.drive_box(part, 0, first, spatial_layer::character);
    std::vector<physics::body_id> found;
    static_cast<void>(simulation.space().overlap(nullptr, first, physics::every_layer, found));
    REQUIRE(found.size() == 1);
    const auto body = found.front();
    CHECK(physics_system::owner_entity(simulation.space().owner_of(body)) == part);
    CHECK(simulation.space().motion_of(body) == physics::body_motion::driven);
    CHECK_FALSE(simulation.space().is_frozen(body));
    simulation.update(boundary_tick);
    auto second = first;
    second.center.x += 32.0F;
    simulation.drive_box(part, 0, second, spatial_layer::character);
    REQUIRE(simulation.space().contains(body));
    CHECK(simulation.space().box_of(body).center == second.center);
    found.clear();
    static_cast<void>(simulation.space().overlap(nullptr, second, physics::every_layer, found));
    REQUIRE(found.size() == 1);
    CHECK(found.front() == body);
    CHECK_FALSE(simulation.space().is_frozen(body));
}

TEST_CASE(
    "rigid simulation waits for a whole swept region and preserves pending motion",
    "[world][physics][simulation_boundary]"
) {
    boundary_world stand;
    stand.load(0);
    stand.load(2);
    const entity owner = stand.make_body({256.0F, 256.0F, 256.0F});
    stand.step();
    const auto body      = stand.physics().body_of(owner);
    auto& moving         = stand.w.edit<rigid_body_component>(owner);
    moving.velocity      = {60000.0F, 7.0F, 0.0F};
    moving.impulse       = {1440.0F, 0.0F, 0.0F};
    const vec3f velocity = moving.velocity;
    const vec3f impulse  = moving.impulse;
    stand.step(4);
    CHECK(stand.frozen(owner));
    CHECK(stand.position(owner) == vec3f{256.0F, 256.0F, 256.0F});
    CHECK(moving.velocity == velocity);
    CHECK(moving.impulse == impulse);
    CHECK(stand.physics().body_of(owner) == body);
    CHECK(stand.physics().space().is_frozen(body));
    CHECK(stand.physics().space().velocity_of(body) == vec3f{});
    stand.load(1);
    stand.step();
    CHECK_FALSE(stand.frozen(owner));
    CHECK(stand.position(owner).x == Approx(1280.0F).margin(0.01F));
    CHECK(stand.physics().body_of(owner) == body);
}

TEST_CASE(
    "a frozen walker does not consume gravity impulses or vertical wishes",
    "[world][physics][simulation_boundary]"
) {
    boundary_world stand;
    stand.load_rectangle(0, 0);
    const entity viewer = stand.viewer({3, 0, 0});
    const entity owner  = stand.make_body({256.0F, 256.0F, 256.0F}, boundary_body::walker);
    stand.physics().set_gravity(-300.0F);
    auto& moving         = stand.w.edit<rigid_body_component>(owner);
    moving.gravity_scale = 1.0F;
    moving.velocity      = {3.0F, 5.0F, 7.0F};
    moving.impulse       = {2.0F, 4.0F, 6.0F};
    stand.w.modify(owner).with<movement_intent_component>();
    auto& wish         = stand.w.edit<movement_intent_component>(owner);
    wish.wish_axes     = axis_flag::xyz;
    wish.wish_velocity = {10.0F, 50.0F, 0.0F};
    stand.step(30);
    CHECK(stand.frozen(owner));
    CHECK(moving.velocity == vec3f{3.0F, 5.0F, 7.0F});
    CHECK(moving.impulse == vec3f{2.0F, 4.0F, 6.0F});
    CHECK(wish.wish_axes == axis_flag::xyz);
    CHECK(wish.wish_velocity == vec3f{10.0F, 50.0F, 0.0F});
    CHECK(stand.position(owner) == vec3f{256.0F, 256.0F, 256.0F});
    stand.view_at(viewer, {0, 0, 0});
    stand.step();
    CHECK_FALSE(stand.frozen(owner));
    CHECK(moving.velocity.y == Approx(54.0F).margin(0.01F));
    CHECK((wish.wish_axes & axis_flag::y) == 0);
    CHECK(stand.position(owner).y == Approx(256.9F).margin(0.01F));
}

TEST_CASE(
    "a reversed movement wish can leave a blocked simulation boundary",
    "[world][physics][simulation_boundary]"
) {
    boundary_world stand;
    stand.load(0);
    const entity owner = stand.make_body({480.0F, 256.0F, 256.0F});
    stand.w.modify(owner).with<movement_intent_component>();
    auto& wish         = stand.w.edit<movement_intent_component>(owner);
    wish.wish_axes     = axis_flag::x;
    wish.wish_velocity = {3000.0F, 0.0F, 0.0F};
    stand.step();
    REQUIRE(stand.frozen(owner));
    CHECK(stand.position(owner).x == 480.0F);
    wish.wish_velocity.x = -600.0F;
    stand.step();
    CHECK_FALSE(stand.frozen(owner));
    CHECK(stand.position(owner).x == Approx(470.0F).margin(0.01F));
}

TEST_CASE(
    "known air unload and reload freeze loose bodies without losing logical spin",
    "[world][physics][simulation_boundary]"
) {
    boundary_world stand;
    stand.load(0);
    const entity owner = stand.make_body({256.0F, 256.0F, 256.0F}, boundary_body::loose);
    stand.step();
    const auto body = stand.physics().body_of(owner);
    stand.grid().unload_column({0, 0});
    auto& moving                                   = stand.w.edit<rigid_body_component>(owner);
    moving.velocity                                = {20.0F, 15.0F, 0.0F};
    moving.impulse                                 = {5.0F, 0.0F, 0.0F};
    stand.w.edit<loose_body_component>(owner).spin = {0.0F, 2.0F, 0.0F};
    const vec3f prior                              = stand.position(owner);
    stand.step(10);
    CHECK(stand.frozen(owner));
    CHECK(stand.position(owner) == prior);
    CHECK(moving.velocity == vec3f{20.0F, 15.0F, 0.0F});
    CHECK(moving.impulse == vec3f{5.0F, 0.0F, 0.0F});
    CHECK(stand.w.get<loose_body_component>(owner).spin == vec3f{0.0F, 2.0F, 0.0F});
    CHECK(stand.physics().space().velocity_of(body) == vec3f{});
    CHECK(stand.physics().space().spin_of(body) == vec3f{});
    CHECK(stand.physics().body_of(owner) == body);
    stand.load(0);
    stand.step();
    CHECK_FALSE(stand.frozen(owner));
    CHECK(stand.position(owner).x > prior.x);
    CHECK(stand.w.get<rigid_body_component>(owner).velocity.x == Approx(25.0F).margin(0.05F));
    CHECK(stand.w.get<loose_body_component>(owner).spin.y > 0.0F);
    CHECK(stand.physics().body_of(owner) == body);
}

TEST_CASE(
    "a loose body cannot cross an unknown gap into a known destination",
    "[world][physics][simulation_boundary]"
) {
    boundary_world stand;
    stand.load(0);
    stand.load(2);
    const entity owner = stand.make_body({256.0F, 256.0F, 256.0F}, boundary_body::loose);
    stand.w.edit<rigid_body_component>(owner).velocity = {61440.0F, 0.0F, 0.0F};
    stand.step();
    CHECK(stand.frozen(owner));
    CHECK(stand.position(owner) == vec3f{256.0F, 256.0F, 256.0F});
    CHECK(stand.w.get<rigid_body_component>(owner).velocity.x == 61440.0F);
}

TEST_CASE(
    "simulation requires every covered column without reserving moving cells",
    "[world][physics][simulation_boundary]"
) {
    boundary_world stand;
    stand.load(0);
    const entity owner =
        stand.make_body({510.0F, 256.0F, 256.0F}, boundary_body::loose, {12.0F, 4.0F, 4.0F});
    stand.step();
    REQUIRE(stand.frozen(owner));
    CHECK_FALSE(stand.grid().fixture_at({63, 32, 32}).is_valid());
    CHECK_FALSE(stand.grid().fixture_at({64, 32, 32}).is_valid());
    stand.load(1);
    stand.step();
    CHECK_FALSE(stand.frozen(owner));
    CHECK(stand.grid().get_fixtures().empty());
}

TEST_CASE(
    "rotated loose bounds participate in loaded coverage", "[world][physics][simulation_boundary]"
) {
    boundary_world stand;
    stand.load(0);
    const entity owner =
        stand.make_body({490.0F, 256.0F, 256.0F}, boundary_body::loose, {2.0F, 2.0F, 48.0F});
    stand.step();
    REQUIRE_FALSE(stand.frozen(owner));
    stand.w.edit<transform_component>(owner).set_rotation_euler({0.0F, 1.57079632679F, 0.0F});
    stand.step();
    CHECK(stand.frozen(owner));
    stand.load(1);
    stand.step();
    CHECK_FALSE(stand.frozen(owner));
}

TEST_CASE(
    "negative columns and explicit query skin stop at a loaded boundary",
    "[world][physics][simulation_boundary]"
) {
    boundary_world stand;
    stand.load(-1);
    const entity owner = stand.make_body({-256.0F, 256.0F, 256.0F});
    stand.step();
    REQUIRE_FALSE(stand.frozen(owner));
    stand.w.edit<transform_component>(owner).set_position({-2.0F, 256.0F, 256.0F});
    stand.step();
    CHECK(stand.frozen(owner));
    CHECK(stand.position(owner).x == -2.0F);
    stand.load(0);
    stand.step();
    CHECK_FALSE(stand.frozen(owner));
}

TEST_CASE(
    "viewers admit overlapping body volumes and combine their simulation zones",
    "[world][physics][simulation_boundary]"
) {
    boundary_world stand;
    stand.load_rectangle(-1, 4);
    stand.viewer({0, 0, 0});
    const entity far = stand.make_body({1800.0F, 256.0F, 256.0F});
    const entity edge =
        stand.make_body({515.0F, 256.0F, 256.0F}, boundary_body::rigid, {32.0F, 4.0F, 4.0F});
    stand.step();
    CHECK(stand.frozen(far));
    CHECK_FALSE(stand.frozen(edge));
    stand.viewer({3, 0, 0});
    stand.step();
    CHECK_FALSE(stand.frozen(far));
}

TEST_CASE(
    "no viewers leave known distant bodies simulated", "[world][physics][simulation_boundary]"
) {
    boundary_world stand;
    stand.load(5);
    const entity owner                                 = stand.make_body({2800.0F, 256.0F, 256.0F});
    stand.w.edit<rigid_body_component>(owner).velocity = {6.0F, 0.0F, 0.0F};
    stand.step();
    CHECK_FALSE(stand.frozen(owner));
    CHECK(stand.position(owner).x == Approx(2800.1F).margin(0.01F));
    const entity member = stand.part();
    stand.drive(member, owner, {2816.0F, 256.0F, 256.0F});
    const auto body = stand.driven_body(member);
    REQUIRE(body.is_valid());
    CHECK(stand.physics().space().box_of(body).center == vec3f{2816.0F, 256.0F, 256.0F});
    CHECK(stand.physics().space().velocity_of(body) == vec3f{});
}

TEST_CASE(
    "a gap between simulation group members does not activate their viewer zone",
    "[world][physics][simulation_boundary]"
) {
    boundary_world stand;
    stand.load_rectangle(-2, 2);
    stand.viewer({0, 0, 0});
    const entity carrier = stand.make_body({-768.0F, 256.0F, 256.0F});
    const entity member  = stand.part();
    stand.step();
    stand.drive(member, carrier, {768.0F, 256.0F, 256.0F});
    stand.step();
    CHECK(stand.frozen(carrier));
    CHECK(stand.position(carrier) == vec3f{-768.0F, 256.0F, 256.0F});
    stand.drive(member, carrier, {256.0F, 256.0F, 256.0F});
    stand.step();
    CHECK_FALSE(stand.frozen(carrier));
    const auto body = stand.driven_body(member);
    REQUIRE(body.is_valid());
    CHECK_FALSE(stand.physics().space().is_frozen(body));
    CHECK(stand.physics().space().box_of(body).center == vec3f{256.0F, 256.0F, 256.0F});
    CHECK(stand.physics().space().velocity_of(body) == vec3f{});
}

TEST_CASE(
    "a simulation group stays active when either its carrier or a driven member overlaps a viewer",
    "[world][physics][simulation_boundary]"
) {
    boundary_world stand;
    stand.load_rectangle(0, 2);
    stand.viewer({0, 0, 0});
    vec3f carrier_position{256.0F, 256.0F, 256.0F};
    vec3f member_position{768.0F, 256.0F, 256.0F};
    SECTION("carrier is inside and member is outside") {}
    SECTION("carrier is outside and member is inside") {
        std::swap(carrier_position, member_position);
    }
    const entity carrier = stand.make_body(carrier_position);
    const entity member  = stand.part();
    stand.step();
    stand.drive(member, carrier, member_position);
    stand.step();
    CHECK_FALSE(stand.frozen(carrier));
    member_position.x += 4.0F;
    stand.drive(member, carrier, member_position);
    const auto body = stand.driven_body(member);
    REQUIRE(body.is_valid());
    stand.step();
    member_position.x += 4.0F;
    stand.drive(member, carrier, member_position);
    CHECK_FALSE(stand.frozen(carrier));
    CHECK_FALSE(stand.physics().space().is_frozen(body));
    CHECK(stand.physics().space().box_of(body).center == member_position);
    CHECK(stand.physics().space().velocity_of(body).x > 0.0F);
}

TEST_CASE(
    "an explicit driven member freezes with its carrier and rebases on resume",
    "[world][physics][simulation_boundary]"
) {
    boundary_world stand;
    stand.load_rectangle(-1, 4);
    const entity viewer  = stand.viewer({0, 0, 0});
    const entity carrier = stand.make_body({256.0F, 256.0F, 256.0F});
    const entity member  = stand.part();
    stand.step();
    stand.drive(member, carrier, {272.0F, 256.0F, 256.0F});
    const auto body = stand.driven_body(member);
    REQUIRE(body.is_valid());
    stand.view_at(viewer, {3, 0, 0});
    stand.step();
    REQUIRE(stand.frozen(carrier));
    CHECK(stand.physics().space().is_frozen(body));
    stand.drive(member, carrier, {292.0F, 256.0F, 256.0F});
    CHECK(stand.physics().space().box_of(body).center == vec3f{272.0F, 256.0F, 256.0F});
    CHECK(stand.physics().space().velocity_of(body) == vec3f{});
    CHECK(stand.physics().space().spin_of(body) == vec3f{});
    stand.view_at(viewer, {0, 0, 0});
    stand.step();
    CHECK_FALSE(stand.frozen(carrier));
    stand.drive(member, carrier, {292.0F, 256.0F, 256.0F});
    CHECK(stand.driven_body(member) == body);
    CHECK(stand.physics().space().box_of(body).center == vec3f{292.0F, 256.0F, 256.0F});
    CHECK(stand.physics().space().velocity_of(body) == vec3f{});
    CHECK(stand.physics().space().spin_of(body) == vec3f{});
}

TEST_CASE(
    "an unknown proposed driven frame is held and gates the next physics tick",
    "[world][physics][simulation_boundary]"
) {
    boundary_world stand;
    stand.load(0);
    const entity carrier = stand.make_body({256.0F, 256.0F, 256.0F});
    const entity member  = stand.part();
    stand.step();
    stand.drive(member, carrier, {272.0F, 256.0F, 256.0F});
    const auto body = stand.driven_body(member);
    REQUIRE(body.is_valid());
    stand.step();
    stand.drive(member, carrier, {768.0F, 256.0F, 256.0F});
    CHECK(stand.physics().space().box_of(body).center == vec3f{272.0F, 256.0F, 256.0F});
    stand.step();
    CHECK(stand.frozen(carrier));
    CHECK(stand.physics().space().is_frozen(body));
    stand.load(1);
    stand.drive(member, carrier, {768.0F, 256.0F, 256.0F});
    stand.step();
    CHECK_FALSE(stand.frozen(carrier));
    stand.drive(member, carrier, {768.0F, 256.0F, 256.0F});
    CHECK(stand.driven_body(member) == body);
    CHECK(stand.physics().space().box_of(body).center == vec3f{768.0F, 256.0F, 256.0F});
    CHECK(stand.physics().space().velocity_of(body) == vec3f{});
}

TEST_CASE(
    "simulation owner rebinding keeps the hit owner and does not launch a driven box",
    "[world][physics][simulation_boundary]"
) {
    boundary_world stand;
    stand.load_rectangle(0, 2);
    const entity first  = stand.make_body({256.0F, 256.0F, 256.0F});
    const entity second = stand.make_body({768.0F, 256.0F, 256.0F});
    const entity member = stand.part();
    stand.step();
    stand.drive(member, first, {272.0F, 256.0F, 256.0F});
    const auto body = stand.driven_body(member);
    REQUIRE(body.is_valid());
    stand.drive(member, second, {784.0F, 256.0F, 256.0F});
    CHECK(stand.driven_body(member) == body);
    CHECK(physics_system::owner_entity(stand.physics().space().owner_of(body)) == member);
    CHECK(stand.physics().space().box_of(body).center == vec3f{784.0F, 256.0F, 256.0F});
    CHECK(stand.physics().space().velocity_of(body) == vec3f{});
    CHECK(stand.physics().space().spin_of(body) == vec3f{});
}

TEST_CASE(
    "an immediate driven update cannot cross unknown columns between known endpoints",
    "[world][physics][simulation_boundary]"
) {
    boundary_world stand;
    stand.load(0);
    stand.load(2);
    const entity carrier = stand.make_body({256.0F, 256.0F, 256.0F});
    const entity member  = stand.part();
    stand.step();
    stand.drive(member, carrier, {272.0F, 256.0F, 256.0F});
    const auto body = stand.driven_body(member);
    REQUIRE(body.is_valid());
    stand.drive(member, carrier, {1280.0F, 256.0F, 256.0F});
    CHECK(stand.physics().space().box_of(body).center == vec3f{272.0F, 256.0F, 256.0F});
    CHECK(stand.physics().space().velocity_of(body) == vec3f{});
    stand.drive(member, carrier, {1280.0F, 256.0F, 256.0F});
    CHECK(stand.physics().space().box_of(body).center == vec3f{272.0F, 256.0F, 256.0F});
    CHECK(stand.physics().space().velocity_of(body) == vec3f{});
    stand.step();
    CHECK(stand.frozen(carrier));
    CHECK(stand.physics().space().is_frozen(body));
}

TEST_CASE(
    "a stale simulation owner cannot bind a recycled carrier entity",
    "[world][physics][simulation_boundary]"
) {
    boundary_world stand;
    stand.load_rectangle(0, 2);
    const entity old    = stand.make_body({256.0F, 256.0F, 256.0F});
    const entity member = stand.part();
    stand.step();
    stand.drive(member, old, {272.0F, 256.0F, 256.0F});
    const auto body = stand.driven_body(member);
    REQUIRE(body.is_valid());
    stand.w.destroy(old);
    const entity replacement = stand.make_body({768.0F, 256.0F, 256.0F});
    REQUIRE(replacement.index == old.index);
    REQUIRE(replacement.generation != old.generation);
    stand.drive(member, old, {288.0F, 256.0F, 256.0F});
    stand.step();
    CHECK_FALSE(stand.frozen(replacement));
    if (stand.physics().space().contains(body)) {
        CHECK(stand.physics().space().box_of(body).center == vec3f{272.0F, 256.0F, 256.0F});
        CHECK(stand.physics().space().velocity_of(body) == vec3f{});
    }
    stand.drive(member, replacement, {784.0F, 256.0F, 256.0F});
    const auto rebound = stand.driven_body(member);
    REQUIRE(rebound.is_valid());
    CHECK(physics_system::owner_entity(stand.physics().space().owner_of(rebound)) == member);
    CHECK(stand.physics().space().velocity_of(rebound) == vec3f{});
}

TEST_CASE(
    "destroying an unstepped driven simulation owner removes its body before index reuse",
    "[world][physics][simulation_boundary]"
) {
    boundary_world stand;
    stand.load(0);
    bool self_owned = true;
    SECTION("the driven part is its own destroyed simulation owner") {}
    SECTION("a distinct carrier is destroyed while its driven part stays alive") {
        self_owned = false;
    }
    const entity carrier = stand.part();
    const entity member  = self_owned ? carrier : stand.part();
    stand.drive(member, carrier, {272.0F, 256.0F, 256.0F});
    const auto prior = stand.driven_body(member);
    REQUIRE(prior.is_valid());
    stand.w.destroy(carrier);
    stand.step();
    CHECK_FALSE(stand.physics().space().contains(prior));
    const entity replacement = stand.part();
    REQUIRE(replacement.index == carrier.index);
    REQUIRE(replacement.generation != carrier.generation);
    const entity rebound_member = self_owned ? replacement : member;
    stand.drive(rebound_member, replacement, {288.0F, 256.0F, 256.0F});
    stand.step();
    const auto rebound = stand.driven_body(rebound_member);
    REQUIRE(rebound.is_valid());
    CHECK(
        physics_system::owner_entity(stand.physics().space().owner_of(rebound)) == rebound_member
    );
    CHECK_FALSE(stand.physics().space().is_frozen(rebound));
    CHECK(stand.physics().space().box_of(rebound).center == vec3f{288.0F, 256.0F, 256.0F});
    CHECK(stand.physics().space().velocity_of(rebound) == vec3f{});
}

TEST_CASE(
    "a frozen body remains an immovable obstacle when an active walker overlaps it",
    "[world][physics][simulation_boundary]"
) {
    for (const auto frozen_motion : {physics::body_motion::walker, physics::body_motion::loose}) {
        INFO("frozen loose " << (frozen_motion == physics::body_motion::loose));
        for (const bool frozen_first : {false, true}) {
            INFO("frozen first " << frozen_first);
            physics::space space;
            physics::solver solver;
            const auto add = [&](vec3f centre, physics::body_motion motion) {
                return space.add({
                    .box           = {.center = centre, .half = {2.0F, 2.0F, 2.0F}},
                    .layer         = 1U,
                    .motion        = motion,
                    .collides_with = 1U,
                });
            };
            physics::body_id frozen;
            physics::body_id active;
            if (frozen_first) {
                frozen = add({0.0F, 10.0F, 0.0F}, frozen_motion);
                active = add({3.0F, 10.0F, 0.0F}, physics::body_motion::walker);
            } else {
                active = add({3.0F, 10.0F, 0.0F}, physics::body_motion::walker);
                frozen = add({0.0F, 10.0F, 0.0F}, frozen_motion);
            }
            space.set_frozen(frozen, true);
            const auto prior         = space.box_of(frozen);
            const vec3f active_prior = space.box_of(active).center;
            solver.part_walkers(space, nullptr);
            CHECK(space.contains(frozen));
            CHECK(space.contains(active));
            CHECK(space.box_of(frozen).center == prior.center);
            CHECK(space.velocity_of(frozen) == vec3f{});
            CHECK(space.box_of(active).center != active_prior);
        }
    }
}

TEST_CASE(
    "a stationary sleeping loose body stays asleep through freeze and resume",
    "[world][physics][simulation_boundary]"
) {
    boundary_world stand;
    stand.load_rectangle(-1, 4);
    const entity viewer = stand.viewer({0, 0, 0});
    const entity owner  = stand.make_body({256.0F, 256.0F, 256.0F}, boundary_body::loose);
    stand.step(120);
    const auto body = stand.physics().body_of(owner);
    REQUIRE(stand.physics().space().is_asleep(body));
    stand.view_at(viewer, {3, 0, 0});
    stand.step(5);
    CHECK(stand.frozen(owner));
    CHECK(stand.physics().space().is_asleep(body));
    stand.view_at(viewer, {0, 0, 0});
    stand.step();
    CHECK_FALSE(stand.frozen(owner));
    CHECK(stand.physics().space().is_asleep(body));
    CHECK(stand.physics().body_of(owner) == body);
}
