#include <catch2/catch_test_macros.hpp>

import std;
import vw.core;
import vw.world;
import vw.game;

using namespace vw;

namespace {

constexpr float32 push_tick = 1.0F / 60.0F;

class push_boundary_world {
public:
    push_boundary_world() {
        w.add_resource<game::game_layers>(game::game_layers::from(w.resource<ecs::layer_table>()));
        w.add_system<game::strike_system>(ecs::tick_stage::react);
        w.add_system<game::body_push_system>(ecs::tick_stage::react);
        auto made = std::make_unique<ecs::world_grid>(w, 8);
        grid      = made.get();
        w.system<ecs::world_grid_system>().set_grid(std::move(made));
        grid->register_column({0, 0}, {});
        grid->register_column({2, 0}, {});
        physics().set_gravity(0.0F);
    }

    auto physics() -> ecs::physics_system& {
        return w.system<ecs::physics_system>();
    }

    auto carrier() -> ecs::entity {
        const auto made =
            w.create()
                .with<ecs::hierarchy_component>()
                .with<ecs::transform_component>()
                .with<ecs::spatial_component>()
                .with<ecs::collider_component>()
                .with<ecs::rigid_body_component>()
                .get_entity();
        w.edit<ecs::transform_component>(made).set_position({256.0F, 256.0F, 256.0F});
        w.edit<ecs::spatial_component>(made).layer = ecs::spatial_layer::character;
        w.edit<ecs::collider_component>(made).set_body({4.0F, 4.0F, 4.0F}, {});
        auto& moving         = w.edit<ecs::rigid_body_component>(made);
        moving.gravity_scale = 0.0F;
        moving.drag          = 0.0F;
        return made;
    }

    auto member(
        ecs::entity owner, bool weapon
    ) -> ecs::entity {
        const auto made =
            w.create()
                .with<ecs::hierarchy_component>()
                .with<ecs::transform_component>()
                .with<ecs::collider_component>()
                .get_entity();
        const auto& layers = w.resource<game::game_layers>();
        w.edit<ecs::collider_component>(made).add_box({
            .name   = weapon ? "blade" : "torso",
            .size   = {2.0F, 2.0F, 2.0F},
            .layers = weapon ? layers.hitbox : layers.hurtbox,
        });
        if (weapon) {
            w.edit<ecs::transform_component>(made).set_position({16.0F, 0.0F, 0.0F});
            w.system<ecs::hierarchy_system>().set_parent(made, owner);
            w.system<game::strike_system>().fit(made, owner);
        } else {
            w.edit<ecs::transform_component>(made).set_position({272.0F, 256.0F, 256.0F});
            w.modify(made).with(
                game::hurtbox_component{
                    owner, game::body_zone::torso, game::hurtbox_shape::authored
                }
            );
        }
        return made;
    }

    auto push() -> void {
        w.system<ecs::transform_system>().update(push_tick);
        w.system<game::body_push_system>().update(push_tick);
    }

    auto driven(
        ecs::entity owner
    ) const -> physics::body_id {
        const auto& space = w.system<ecs::physics_system>().space();
        std::vector<physics::body_id> found;
        static_cast<void>(space.overlap(
            nullptr,
            physics::upright_box({-4096.0F, -4096.0F, -4096.0F}, {4096.0F, 4096.0F, 4096.0F}),
            physics::every_layer,
            found
        ));
        const auto held = std::ranges::find_if(found, [&](physics::body_id body) {
            return ecs::physics_system::owner_entity(space.owner_of(body)) == owner &&
                space.motion_of(body) == physics::body_motion::driven;
        });
        return held != found.end() ? *held : physics::body_id{};
    }

    ecs::world w;
    ecs::world_grid* grid = nullptr;
};

}  // namespace

TEST_CASE(
    "a projectile blast wakes nearby cells without carving", "[game][body_push][cells]"
) {
    push_boundary_world stand;
    auto& settings   = stand.w.system<ecs::cell_simulation_system>().settings();
    settings.enabled = false;
    constexpr voxel grain{color_ids::amber[9], material_ids::debug_fall};
    auto edit = stand.grid->begin_edit();
    REQUIRE(edit);
    REQUIRE(edit->set_voxel({16, 16, 16}, grain));
    REQUIRE(edit->set_voxel({22, 16, 16}, grain));
    REQUIRE(edit->set_voxel({22, 18, 16}, grain));
    REQUIRE(edit->set_voxel({22, 22, 22}, grain));
    REQUIRE(edit->set_voxel({23, 16, 16}, grain));
    REQUIRE(edit->commit());
    settings.enabled = true;
    const auto* held = stand.grid->find_chunk({});
    REQUIRE(held);
    REQUIRE(held->activity().none());
    const auto cursor = stand.grid->edit_serial();
    constexpr vec3f point{132.0F, 132.0F, 132.0F};
    stand.w.post_tick_event(game::projectile_hit{.point = point});
    stand.push();
    CHECK(held->activity().none());
    stand.w.post_tick_event(game::projectile_hit{.point = point, .stun_seconds = 1.0F});
    stand.push();
    const auto* active = held->active_cells(2 + 8 * 2 + 64 * 2);
    REQUIRE(active);
    CHECK(active->count() == 3);
    CHECK(active->test(0));
    CHECK(active->test(6));
    CHECK(active->test(6 + 64 * 2));
    CHECK_FALSE(active->test(6 + 8 * 6 + 64 * 6));
    CHECK(stand.grid->matter_at({16, 16, 16}) == grain);
    CHECK(stand.grid->matter_at({22, 16, 16}) == grain);
    CHECK(stand.grid->matter_at({22, 18, 16}) == grain);
    CHECK(stand.grid->matter_at({22, 22, 22}) == grain);
    CHECK(stand.grid->matter_at({23, 16, 16}) == grain);
    const auto batches = stand.grid->edits_since(cursor);
    REQUIRE(batches);
    REQUIRE(batches->size() == 1);
    CHECK(batches->front().cells.empty());
    REQUIRE(batches->front().chunks.size() == 1);
    CHECK(batches->front().chunks.front().activity);
}

TEST_CASE(
    "body push binds authored hurtboxes to the carrier simulation boundary",
    "[game][body_push][simulation_boundary]"
) {
    push_boundary_world stand;
    const auto carrier = stand.carrier();
    const auto part    = stand.member(carrier, false);
    stand.physics().update(push_tick);
    stand.push();
    const auto body = stand.driven(part);
    REQUIRE(body.is_valid());
    const auto before = stand.physics().space().box_of(body);
    stand.w.edit<ecs::rigid_body_component>(carrier).velocity = {61440.0F, 0.0F, 0.0F};
    stand.physics().update(push_tick);
    REQUIRE(stand.w.get<ecs::rigid_body_state_component>(carrier).frozen);
    stand.w.edit<ecs::transform_component>(part).set_position({276.0F, 256.0F, 256.0F});
    stand.push();
    CHECK(stand.driven(part) == body);
    CHECK(stand.physics().space().box_of(body).center == before.center);
    CHECK(stand.physics().space().is_frozen(body));
    CHECK(stand.physics().space().velocity_of(body) == vec3f{});
    stand.grid->register_column({1, 0}, {});
    stand.physics().update(push_tick);
    REQUIRE_FALSE(stand.w.get<ecs::rigid_body_state_component>(carrier).frozen);
    stand.push();
    CHECK(stand.driven(part) == body);
    CHECK(stand.physics().space().box_of(body).center != before.center);
    CHECK(stand.physics().space().velocity_of(body) == vec3f{});
    CHECK(stand.physics().space().spin_of(body) == vec3f{});
}

TEST_CASE(
    "body push binds a weapon to its hierarchy carrier rather than its hit owner",
    "[game][body_push][simulation_boundary]"
) {
    push_boundary_world stand;
    const auto carrier = stand.carrier();
    const auto weapon  = stand.member(carrier, true);
    stand.physics().update(push_tick);
    stand.push();
    const auto body = stand.driven(weapon);
    REQUIRE(body.is_valid());
    const auto before = stand.physics().space().box_of(body);
    CHECK(ecs::physics_system::owner_entity(stand.physics().space().owner_of(body)) == weapon);
    stand.w.edit<ecs::rigid_body_component>(carrier).velocity = {61440.0F, 0.0F, 0.0F};
    stand.physics().update(push_tick);
    REQUIRE(stand.w.get<ecs::rigid_body_state_component>(carrier).frozen);
    stand.w.edit<ecs::transform_component>(weapon).set_position({24.0F, 0.0F, 0.0F});
    stand.push();
    CHECK(stand.driven(weapon) == body);
    CHECK(stand.physics().space().box_of(body).center == before.center);
    CHECK(stand.physics().space().velocity_of(body) == vec3f{});
    stand.grid->register_column({1, 0}, {});
    stand.physics().update(push_tick);
    REQUIRE_FALSE(stand.w.get<ecs::rigid_body_state_component>(carrier).frozen);
    stand.push();
    CHECK(stand.driven(weapon) == body);
    CHECK(ecs::physics_system::owner_entity(stand.physics().space().owner_of(body)) == weapon);
    CHECK(stand.physics().space().box_of(body).center != before.center);
    CHECK(stand.physics().space().velocity_of(body) == vec3f{});
    CHECK(stand.physics().space().spin_of(body) == vec3f{});
    stand.w.edit<ecs::transform_component>(weapon).set_position({28.0F, 0.0F, 0.0F});
    stand.push();
    CHECK(stand.driven(weapon) == body);
    CHECK(stand.physics().space().velocity_of(body).x > 0.0F);
}
