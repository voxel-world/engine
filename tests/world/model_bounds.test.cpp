#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

import std;

import vw.core;
import vw.world.content;
import vw.world;

using namespace vw;
using namespace vw::ecs;
using Catch::Approx;

static_assert(sizeof(world_transform_component) == 136);
static_assert(sizeof(moving_transform_component) == 128);

namespace {

auto make_model(
    world& w, std::string_view name = "visual", vec3i size = {4, 6, 8}
) -> entity {
    auto model = w.resource<vw::content::model_registry>().create(name, size.x, size.y, size.z);
    model->fill(voxels::green[4]);
    const entity ent = w.create().with<transform_component>().with<model_component>().get_entity();
    w.edit<model_component>(ent).set_model(std::move(model));
    return ent;
}

TEST_CASE(
    "a late transform removal survives the end of frame change reset", "[world][model-bounds]"
) {
    world w;
    const entity ent = make_model(w);
    w.step();
    REQUIRE(w.get<model_bounds_component>(ent).valid);
    w.clear_changed();
    w.modify(ent).without<transform_component>();
    w.clear_changed();
    w.system<model_system>().refresh_bounds();
    REQUIRE_FALSE(w.get<model_bounds_component>(ent).valid);
    REQUIRE(std::ranges::contains(w.changed<model_bounds_component>(), ent));
}

auto require_same(
    const spatial::aabb& actual, const spatial::aabb& expected
) -> void {
    REQUIRE(actual.min.x == Approx(expected.min.x));
    REQUIRE(actual.min.y == Approx(expected.min.y));
    REQUIRE(actual.min.z == Approx(expected.min.z));
    REQUIRE(actual.max.x == Approx(expected.max.x));
    REQUIRE(actual.max.y == Approx(expected.max.y));
    REQUIRE(actual.max.z == Approx(expected.max.z));
}

auto corner_bounds(
    const spatial::aabb& local, const mat4f& matrix, bool padding = true
) -> spatial::aabb {
    vec3f lo{std::numeric_limits<float32>::max()};
    vec3f hi{std::numeric_limits<float32>::lowest()};
    for (uint32 corner = 0; corner < 8; ++corner) {
        const vec3f position = matrix *
            vec3f{
                (corner & 1U) != 0 ? local.max.x : local.min.x,
                (corner & 2U) != 0 ? local.max.y : local.min.y,
                (corner & 4U) != 0 ? local.max.z : local.min.z,
            };
        lo.x = std::min(lo.x, position.x);
        lo.y = std::min(lo.y, position.y);
        lo.z = std::min(lo.z, position.z);
        hi.x = std::max(hi.x, position.x);
        hi.y = std::max(hi.y, position.y);
        hi.z = std::max(hi.z, position.z);
    }
    const vec3f reserve{
        padding ? math::length(vec3f{matrix[0, 0], matrix[1, 0], matrix[2, 0]}) : 0.0F
    };
    return {lo - reserve, hi + reserve};
}

class visual_pose_system final {
public:
    static constexpr std::string_view system_name = "visual_pose_test";

    explicit visual_pose_system(
        world& w
    )
        : world_{&w} {}

    auto move(
        entity ent
    ) -> void {
        target_ = ent;
    }

    auto update(
        float32
    ) -> void {
        if (!target_.is_valid()) {
            return;
        }
        auto& placed = world_->edit<transform_component>(target_);
        placed.set_rotation(math::quat_look_y({1.0F, 0.0F, 0.0F}));
        placed.set_scale({2.0F, 3.0F, 0.5F});
        target_ = invalid_entity;
    }

private:
    world* world_;
    entity target_;
};

}  // namespace

TEST_CASE(
    "visual bounds exist without collision components", "[world][model_bounds]"
) {
    world w;
    const entity ent = make_model(w);
    w.step();

    const auto& bounds = w.get<model_bounds_component>(ent);
    REQUIRE(bounds.valid);
    REQUIRE_FALSE(w.has<spatial_component>(ent));
    REQUIRE_FALSE(w.has<collider_component>(ent));
    require_same(bounds.local_bounds, {{0.0F, 0.0F, 0.0F}, {4.0F, 6.0F, 8.0F}});
    require_same(bounds.tick_bounds, {{-1.0F, -1.0F, -1.0F}, {5.0F, 7.0F, 9.0F}});
}

TEST_CASE(
    "colliders alone do not create model bounds", "[world][model_bounds]"
) {
    world w;
    const entity ent =
        w.create().with<transform_component>().with<collider_component>().get_entity();
    w.edit<collider_component>(ent).set_body({20.0F, 20.0F, 20.0F}, {});
    w.step();
    REQUIRE_FALSE(w.has<model_bounds_component>(ent));
}

TEST_CASE(
    "visual bounds transform all corners through pivot and scaled hierarchy",
    "[world][model_bounds]"
) {
    world w;
    const entity parent =
        w.create().with<transform_component>().with<hierarchy_component>().get_entity();
    const entity ent = make_model(w);
    w.modify(ent).with<hierarchy_component>();
    w.system<hierarchy_system>().set_parent(ent, parent);
    w.edit<transform_component>(parent).set_position({7.0F, -2.0F, 11.0F});
    w.edit<transform_component>(parent).set_scale({0.25F, 3.0F, 2.0F});
    w.edit<transform_component>(ent).set_position({1.0F, 4.0F, -3.0F});
    w.edit<transform_component>(ent).set_rotation(math::quat_look_y({1.0F, 0.0F, 1.0F}));
    w.edit<transform_component>(ent).set_scale({2.0F, 0.5F, -1.0F});
    w.edit<model_component>(ent).set_pivot({2.0F, 1.0F, 3.0F});
    w.step();

    const auto& bounds = w.get<model_bounds_component>(ent);
    const auto& model  = w.get<model_component>(ent);
    require_same(
        bounds.tick_bounds,
        corner_bounds(bounds.local_bounds, model_matrix(world_matrix_of(w, ent), model))
    );
    require_same(
        bounds.shown_bounds,
        corner_bounds(bounds.local_bounds, model_matrix(shown_matrix_of(w, ent), model))
    );
}

TEST_CASE(
    "shown visual bounds follow intermediate parent rotation and scale",
    "[world][model_bounds][shown]"
) {
    world w;
    auto& pose = w.add_system<visual_pose_system>(tick_stage::intent);
    const entity parent =
        w.create().with<transform_component>().with<hierarchy_component>().get_entity();
    const entity ent = make_model(w);
    w.modify(ent).with<hierarchy_component>();
    w.system<hierarchy_system>().set_parent(ent, parent);
    w.edit<transform_component>(ent).set_position({12.0F, 0.0F, 0.0F});
    w.edit<model_component>(ent).set_pivot({1.0F, 2.0F, 0.0F});
    w.step();
    pose.move(parent);
    w.step();
    w.update(1.0F / 120.0F);

    const auto& bounds = w.get<model_bounds_component>(ent);
    const auto& model  = w.get<model_component>(ent);
    require_same(
        bounds.shown_bounds,
        corner_bounds(bounds.local_bounds, model_matrix(shown_matrix_of(w, ent), model))
    );
    require_same(
        bounds.tick_bounds,
        corner_bounds(bounds.local_bounds, model_matrix(world_matrix_of(w, ent), model))
    );
    REQUIRE(bounds.shown_bounds.max.x != Approx(bounds.tick_bounds.max.x));
}

TEST_CASE(
    "oversized sensors never enlarge visual bounds", "[world][model_bounds]"
) {
    world w;
    const entity ent = make_model(w);
    w.step();
    const auto before = w.get<model_bounds_component>(ent).tick_bounds;
    w.modify(ent).with<collider_component>().with<spatial_component>();
    w.edit<collider_component>(ent).set_body({2000.0F, 2000.0F, 2000.0F}, {});
    w.step();
    require_same(w.get<model_bounds_component>(ent).tick_bounds, before);
}

TEST_CASE(
    "model replacement and clearing invalidate visual bounds", "[world][model_bounds]"
) {
    world w;
    const entity ent = make_model(w);
    w.step();
    const uint64 revision = w.get<model_bounds_component>(ent).revision;
    auto replacement = w.resource<vw::content::model_registry>().create("replacement", 10, 2, 3);
    w.edit<model_component>(ent).set_model(std::move(replacement));
    w.system<model_system>().refresh_bounds();
    REQUIRE(w.get<model_bounds_component>(ent).local_bounds.max.x == 10.0F);
    REQUIRE(w.get<model_bounds_component>(ent).revision > revision);

    w.edit<model_component>(ent).set_model({});
    w.system<model_system>().refresh_bounds();
    REQUIRE_FALSE(w.get<model_bounds_component>(ent).valid);
}

TEST_CASE(
    "in place model identity and dimensions refresh the bounds revision", "[world][model_bounds]"
) {
    world w;
    const entity ent = make_model(w);
    w.step();
    const auto legacy     = w.resource<vw::content::model_registry>().get("visual");
    const auto* address   = legacy.get();
    const uint64 revision = w.get<model_bounds_component>(ent).revision;
    auto replacement      = w.resource<vw::content::model_registry>().create("in_place", 17, 5, 2);
    static_cast<void>(w.edit<model_component>(ent));
    *legacy = std::move(*replacement);
    w.system<model_system>().refresh_bounds();
    REQUIRE(legacy.get() == address);
    REQUIRE(w.get<model_bounds_component>(ent).local_bounds.max.x == 17.0F);
    REQUIRE(w.get<model_bounds_component>(ent).revision > revision);

    const uint64 replaced = w.get<model_bounds_component>(ent).revision;
    w.edit<model_component>(ent).set_voxel(0, 0, 0, voxels::green[4]);
    w.system<model_system>().refresh_bounds();
    REQUIRE(w.get<model_bounds_component>(ent).revision > replaced);
}

TEST_CASE(
    "hidden models and removed transforms leave no valid visual bounds", "[world][model_bounds]"
) {
    world w;
    const entity ent = make_model(w);
    w.step();
    w.edit<model_component>(ent).visible = false;
    w.system<model_system>().refresh_bounds();
    REQUIRE_FALSE(w.get<model_bounds_component>(ent).valid);
    w.edit<model_component>(ent).visible = true;
    w.system<model_system>().refresh_bounds();
    REQUIRE(w.get<model_bounds_component>(ent).valid);

    w.modify(ent).without<transform_component>();
    w.system<model_system>().refresh_bounds();
    REQUIRE_FALSE(w.get<model_bounds_component>(ent).valid);
    w.modify(ent).with<transform_component>();
    w.step();
    REQUIRE(w.get<model_bounds_component>(ent).valid);
    w.modify(ent).without<model_component>();
    REQUIRE_FALSE(w.has<model_bounds_component>(ent));
}

TEST_CASE(
    "late pivot and transform edits refresh before rendering", "[world][model_bounds]"
) {
    world w;
    const entity ent = make_model(w);
    w.step();
    w.edit<transform_component>(ent).set_position({13.0F, 17.0F, 19.0F});
    w.edit<model_component>(ent).set_pivot({2.0F, 3.0F, 4.0F});
    w.system<model_system>().refresh_bounds();
    const auto& bounds = w.get<model_bounds_component>(ent);
    require_same(bounds.tick_bounds, {{10.0F, 13.0F, 14.0F}, {16.0F, 21.0F, 24.0F}});
    require_same(bounds.shown_bounds, bounds.tick_bounds);
}

TEST_CASE(
    "idle visual models keep their cached revision", "[world][model_bounds]"
) {
    world w;
    const entity ent = make_model(w);
    w.step();
    const uint64 revision = w.get<model_bounds_component>(ent).revision;
    w.step();
    w.system<model_system>().refresh_bounds();
    REQUIRE(w.get<model_bounds_component>(ent).revision == revision);
}

TEST_CASE(
    "unrelated late transforms do not replay interpolated visual poses",
    "[world][model_bounds][shown]"
) {
    world w;
    auto& pose          = w.add_system<visual_pose_system>(tick_stage::intent);
    const entity ent    = make_model(w);
    const entity viewer = w.create().with<transform_component>().get_entity();
    w.step();
    pose.move(ent);
    w.step();
    w.update(1.0F / 120.0F);
    const uint64 revision = w.get<model_bounds_component>(ent).revision;
    const auto bounds     = w.get<model_bounds_component>(ent).shown_bounds;

    w.edit<transform_component>(viewer).set_position({100.0F, 0.0F, 0.0F});
    w.system<model_system>().refresh_bounds();

    REQUIRE(w.get<model_bounds_component>(ent).revision == revision);
    require_same(w.get<model_bounds_component>(ent).shown_bounds, bounds);
    REQUIRE(std::ranges::contains(w.registry().requested<transform_component>(), viewer));
}

TEST_CASE(
    "shared model edits refresh every visual holder", "[world][model_bounds]"
) {
    world w;
    const entity first = make_model(w, "shared");
    const entity second =
        w.create().with<transform_component>().with<model_component>().get_entity();
    w.edit<model_component>(second).set_model(w.get<model_component>(first).resource);
    w.edit<transform_component>(second).set_position({20.0F, 0.0F, 0.0F});
    w.step();
    const uint64 revision = w.get<model_bounds_component>(second).revision;

    w.edit<model_component>(first).set_pivot({2.0F, 3.0F, 4.0F});
    w.system<model_system>().refresh_bounds();
    REQUIRE(w.get<model_bounds_component>(second).revision > revision);
    require_same(
        w.get<model_bounds_component>(second).tick_bounds,
        {{17.0F, -4.0F, -5.0F}, {23.0F, 4.0F, 5.0F}}
    );

    auto replacement = w.resource<vw::content::model_registry>().create("shared_resize", 13, 7, 3);
    static_cast<void>(w.edit<model_component>(first));
    *w.resource<vw::content::model_registry>().get("shared") = std::move(*replacement);
    w.system<model_system>().refresh_bounds();
    REQUIRE(w.get<model_bounds_component>(second).local_bounds.max == vec3f{13.0F, 7.0F, 3.0F});
    require_same(
        w.get<model_bounds_component>(second).tick_bounds,
        {{19.0F, -1.0F, -1.0F}, {34.0F, 8.0F, 4.0F}}
    );

    const uint64 resized_revision = w.get<model_bounds_component>(first).revision;
    w.edit<model_component>(second).set_voxel(0, 0, 0, voxels::green[4]);
    w.system<model_system>().refresh_bounds();
    REQUIRE(w.get<model_bounds_component>(first).revision > resized_revision);
}

TEST_CASE(
    "shared model registrations follow rebind and holder removal", "[world][model_bounds]"
) {
    world w;
    const entity first     = make_model(w, "held_shared");
    const entity second    = make_model(w, "rebound");
    const auto independent = w.get<model_component>(second).resource;
    w.edit<model_component>(second).set_model(w.get<model_component>(first).resource);
    w.step();

    w.edit<model_component>(second).set_model(independent);
    w.system<model_system>().refresh_bounds();
    const uint64 independent_revision = w.get<model_bounds_component>(second).revision;
    w.edit<model_component>(first).set_pivot({1.0F, 2.0F, 3.0F});
    w.system<model_system>().refresh_bounds();
    REQUIRE(w.get<model_bounds_component>(second).revision == independent_revision);

    w.edit<model_component>(second).set_model(w.get<model_component>(first).resource);
    w.system<model_system>().refresh_bounds();
    w.modify(first).without<model_component>();
    w.edit<model_component>(second).set_pivot({3.0F, 2.0F, 1.0F});
    w.system<model_system>().refresh_bounds();
    REQUIRE_FALSE(w.has<model_bounds_component>(first));
    require_same(
        w.get<model_bounds_component>(second).tick_bounds,
        {{-4.0F, -3.0F, -2.0F}, {2.0F, 5.0F, 8.0F}}
    );

    const auto shared = w.get<model_component>(second).resource;
    w.destroy(second);
    const entity reused = make_model(w, "reused_slot");
    w.modify(first).with<model_component>();
    w.edit<model_component>(first).set_model(shared);
    w.system<model_system>().refresh_bounds();
    const uint64 reused_revision = w.get<model_bounds_component>(reused).revision;
    w.edit<model_component>(first).set_pivot({10.0F, 10.0F, 10.0F});
    w.system<model_system>().refresh_bounds();
    REQUIRE(w.get<model_bounds_component>(reused).revision == reused_revision);
}

TEST_CASE(
    "model identity index collisions do not mix independent assets", "[world][model_bounds]"
) {
    vw::content::model_registry external;
    world w;
    const entity first = make_model(w, "local_pool");
    const entity second =
        w.create().with<transform_component>().with<model_component>().get_entity();
    auto other = external.create("other_pool", 3, 4, 5);
    REQUIRE(other->get_identity().index == w.get<model_component>(first).get_identity().index);
    w.edit<model_component>(second).set_model(std::move(other));
    w.step();
    const uint64 revision = w.get<model_bounds_component>(second).revision;

    w.edit<model_component>(first).set_pivot({5.0F, 6.0F, 7.0F});
    w.system<model_system>().refresh_bounds();
    REQUIRE(w.get<model_bounds_component>(second).revision == revision);
    require_same(
        w.get<model_bounds_component>(second).tick_bounds,
        {{-1.0F, -1.0F, -1.0F}, {4.0F, 5.0F, 6.0F}}
    );
}

TEST_CASE(
    "rebind and shared mutation in one edit refresh prior holders", "[world][model_bounds]"
) {
    world w;
    const entity first  = make_model(w, "rebind_shared");
    const entity second = make_model(w, "rebind_previous");
    w.step();
    const uint64 revision = w.get<model_bounds_component>(first).revision;

    auto& rebound = w.edit<model_component>(second);
    rebound.set_model(w.get<model_component>(first).resource);
    rebound.set_pivot({1.0F, 2.0F, 3.0F});
    w.system<model_system>().refresh_bounds();

    REQUIRE(w.get<model_bounds_component>(first).revision > revision);
    require_same(
        w.get<model_bounds_component>(first).tick_bounds,
        {{-2.0F, -3.0F, -4.0F}, {4.0F, 5.0F, 6.0F}}
    );
    require_same(
        w.get<model_bounds_component>(second).tick_bounds,
        w.get<model_bounds_component>(first).tick_bounds
    );
}

TEST_CASE(
    "rebind and in place identity replacement keep all prior model holders", "[world][model_bounds]"
) {
    world w;
    const entity first  = make_model(w, "stable_pointer_shared");
    const entity second = make_model(w, "stable_pointer_other");
    w.step();
    const uint64 revision = w.get<model_bounds_component>(first).revision;
    auto replacement =
        w.resource<vw::content::model_registry>().create("stable_pointer_replacement", 19, 11, 3);
    auto& rebound = w.edit<model_component>(second);
    rebound.set_model(w.get<model_component>(first).resource);
    *w.resource<vw::content::model_registry>().get("stable_pointer_shared") =
        std::move(*replacement);
    w.system<model_system>().refresh_bounds();

    REQUIRE(w.get<model_bounds_component>(first).revision > revision);
    REQUIRE(w.get<model_bounds_component>(first).local_bounds.max == vec3f{19.0F, 11.0F, 3.0F});
    require_same(
        w.get<model_bounds_component>(second).tick_bounds,
        w.get<model_bounds_component>(first).tick_bounds
    );

    w.edit<model_component>(first).set_pivot({2.0F, 3.0F, 1.0F});
    w.system<model_system>().refresh_bounds();
    require_same(
        w.get<model_bounds_component>(second).tick_bounds,
        {{-3.0F, -4.0F, -2.0F}, {18.0F, 9.0F, 3.0F}}
    );
}

TEST_CASE(
    "reverse model buckets survive deletion and reuse", "[world][model_bounds]"
) {
    world w;
    std::array<entity, 48> original;
    for (uint32 index = 0; index < original.size(); ++index) {
        original[index] = make_model(w, std::format("bucket_original_{}", index));
    }
    w.step();
    for (uint32 index = 0; index < original.size(); index += 2) {
        w.destroy(original[index]);
    }
    std::array<entity, 24> replacements;
    for (uint32 index = 0; index < replacements.size(); ++index) {
        replacements[index] = make_model(w, std::format("bucket_reused_{}", index));
    }
    w.step();
    for (uint32 index = 0; index < replacements.size(); ++index) {
        auto& rebound = w.edit<model_component>(replacements[index]);
        rebound.set_model(w.get<model_component>(original[index * 2 + 1]).resource);
        rebound.set_pivot({static_cast<float32>(index), 0.0F, 0.0F});
    }
    w.system<model_system>().refresh_bounds();
    for (uint32 index = 0; index < replacements.size(); ++index) {
        const auto& held    = w.get<model_bounds_component>(original[index * 2 + 1]);
        const auto& rebound = w.get<model_bounds_component>(replacements[index]);
        require_same(rebound.tick_bounds, held.tick_bounds);
        REQUIRE(held.tick_bounds.min.x == Approx(-static_cast<float32>(index) - 1.0F));
    }
    for (uint32 index = 0; index < replacements.size(); ++index) {
        w.destroy(original[index * 2 + 1]);
        w.destroy(replacements[index]);
    }
    const entity fresh = make_model(w, "buckets_all_recycled");
    w.step();
    w.edit<model_component>(fresh).set_pivot({2.0F, 0.0F, 0.0F});
    w.system<model_system>().refresh_bounds();
    REQUIRE(w.get<model_bounds_component>(fresh).tick_bounds.min.x == -3.0F);
}

TEST_CASE(
    "raw model bounds preserve axes below the sway reserve precision", "[world][model_bounds]"
) {
    world w;
    const entity ent = make_model(w);
    w.edit<transform_component>(ent).set_scale({1e8F, 1e-8F, 1.0F});
    w.step();
    const auto& bounds = w.get<model_bounds_component>(ent);
    REQUIRE(bounds.raw_tick_bounds.min.y == 0.0F);
    REQUIRE(bounds.raw_tick_bounds.max.y == Approx(6e-8F));
    REQUIRE(bounds.raw_tick_bounds.size().y > 0.0F);
    REQUIRE(bounds.tick_bounds.max.y > 1.0F);

    w.edit<model_component>(ent).set_model(nullptr);
    w.system<model_system>().refresh_bounds();
    REQUIRE_FALSE(w.get<model_bounds_component>(ent).valid);
    require_same(w.get<model_bounds_component>(ent).raw_tick_bounds, {});
}

TEST_CASE(
    "legacy model proxies reuse raw bounds and retain collider union", "[world][model_bounds]"
) {
    world w;
    const entity parent =
        w.create().with<transform_component>().with<hierarchy_component>().get_entity();
    const entity ent = make_model(w);
    w.modify(ent).with<hierarchy_component>().with<spatial_component>();
    w.system<hierarchy_system>().set_parent(ent, parent);
    w.edit<transform_component>(parent).set_position({11.0F, 17.0F, -5.0F});
    w.edit<transform_component>(parent).set_scale({2.0F, 0.5F, 1.0F});
    w.edit<transform_component>(ent).set_rotation(math::quat_look_y({1.0F, 0.0F, 1.0F}));
    w.edit<transform_component>(ent).set_scale({-0.5F, 2.0F, 3.0F});
    w.edit<model_component>(ent).set_pivot({1.0F, 2.0F, 3.0F});
    w.step();
    const auto& bounds  = w.get<model_bounds_component>(ent);
    const auto expected = corner_bounds(
        bounds.local_bounds,
        model_matrix(world_matrix_of(w, ent), w.get<model_component>(ent)),
        false
    );
    require_same(bounds.raw_tick_bounds, expected);
    require_same(w.get<spatial_bounds_component>(ent).bounds, expected);

    w.modify(ent).with<collider_component>();
    w.edit<collider_component>(ent).set_body({200.0F, 100.0F, 80.0F}, {});
    w.registry().request_change<spatial_component>(ent);
    w.step();
    const auto& placed     = w.get<transform_component>(ent);
    const auto body_matrix = math::translation_matrix(placed.get_position()) *
        math::rotation_matrix(placed.get_rotation());
    const auto body_bounds =
        corner_bounds({{-100.0F, -50.0F, -40.0F}, {100.0F, 50.0F, 40.0F}}, body_matrix, false);
    require_same(
        w.get<spatial_bounds_component>(ent).bounds, spatial::aabb::merge(expected, body_bounds)
    );

    w.edit<model_component>(ent).visible = false;
    w.registry().request_change<spatial_component>(ent);
    w.step();
    REQUIRE_FALSE(w.get<model_bounds_component>(ent).valid);
    require_same(
        w.get<spatial_bounds_component>(ent).bounds, spatial::aabb::merge(expected, body_bounds)
    );
}

TEST_CASE(
    "a recycled model holder cannot inherit an unfinished edit stamp", "[world][model-bounds]"
) {
    world w;
    const entity original = make_model(w, "stamp_shared");
    const auto shared     = w.get<model_component>(original).resource;
    const entity removed  = make_model(w, "stamp_removed");
    w.step();
    w.clear_changed();
    w.edit<model_component>(removed).visible = false;
    w.destroy(removed);
    const entity recycled =
        w.create().with<transform_component>().with<model_component>().get_entity();
    REQUIRE(recycled.index == removed.index);
    REQUIRE(recycled != removed);
    auto& assigned = w.edit<model_component>(recycled);
    assigned.set_model(shared);
    assigned.set_pivot({1.0F, 2.0F, 3.0F});
    w.system<model_system>().refresh_bounds();
    const auto expected = corner_bounds(
        {{}, {4.0F, 6.0F, 8.0F}},
        model_matrix(world_matrix_of(w, original), w.get<model_component>(original))
    );
    require_same(w.get<model_bounds_component>(original).tick_bounds, expected);
    REQUIRE(std::ranges::contains(w.changed<model_bounds_component>(), original));
}

TEST_CASE(
    "transform writer queues bounds of modeled descendants of unmodeled parents",
    "[world][model_bounds]"
) {
    world w;
    const entity parent =
        w.create().with<transform_component>().with<hierarchy_component>().get_entity();
    const entity child = make_model(w, "writer_descendant");
    w.modify(child).with<hierarchy_component>();
    w.system<hierarchy_system>().set_parent(child, parent);
    w.step();
    w.clear_changed();
    const uint64 revision = w.get<model_bounds_component>(child).revision;
    transform pose        = w.get<transform_component>(parent);
    pose.set_position({11.0F, 17.0F, 23.0F});
    pose.set_rotation(math::quat_look_y({1.0F, 0.0F, 1.0F}));
    pose.set_scale({2.0F, 0.5F, 3.0F});
    auto& transforms = w.system<transform_system>();
    transforms.set_with_matrix(parent, pose, pose.calc_matrix());
    transforms.update(0.0F);

    REQUIRE_FALSE(w.has<model_bounds_component>(parent));
    REQUIRE(std::ranges::contains(w.registry().requested<model_bounds_component>(), child));
    REQUIRE_FALSE(std::ranges::contains(w.registry().requested<model_bounds_component>(), parent));
    w.system<model_system>().refresh_bounds();
    const auto& bounds = w.get<model_bounds_component>(child);
    REQUIRE(bounds.revision > revision);
    require_same(
        bounds.tick_bounds,
        corner_bounds(
            bounds.local_bounds,
            model_matrix(world_matrix_of(w, child), w.get<model_component>(child))
        )
    );
}

TEST_CASE(
    "transform model presence follows component lifecycle in either order", "[world][model_bounds]"
) {
    world w;
    auto& pose       = w.add_system<visual_pose_system>(tick_stage::intent);
    const entity ent = w.create().with<model_component>().with<transform_component>().get_entity();
    auto model       = w.resource<vw::content::model_registry>().create("presence_first", 4, 6, 8);
    w.edit<model_component>(ent).set_model(std::move(model));
    REQUIRE(w.get<world_transform_component>(ent).model_present);
    w.step();
    pose.move(ent);
    w.step();
    REQUIRE(w.get<moving_transform_component>(ent).model_present);

    w.edit<model_component>(ent).visible = false;
    w.system<model_system>().refresh_bounds();
    REQUIRE(w.get<world_transform_component>(ent).model_present);
    REQUIRE(w.get<moving_transform_component>(ent).model_present);
    w.edit<model_component>(ent).set_model(nullptr);
    w.system<model_system>().refresh_bounds();
    REQUIRE(w.get<world_transform_component>(ent).model_present);
    REQUIRE(w.get<moving_transform_component>(ent).model_present);

    w.modify(ent).without<model_component>();
    REQUIRE_FALSE(w.get<world_transform_component>(ent).model_present);
    REQUIRE_FALSE(w.get<moving_transform_component>(ent).model_present);
    w.system<transform_system>().show(0.0F);
    REQUIRE_FALSE(std::ranges::contains(w.registry().requested<model_bounds_component>(), ent));
    w.modify(ent).with<model_component>();
    REQUIRE(w.get<world_transform_component>(ent).model_present);
    REQUIRE(w.get<moving_transform_component>(ent).model_present);
    w.modify(ent).without<transform_component>();
    w.modify(ent).with<transform_component>();
    REQUIRE(w.get<world_transform_component>(ent).model_present);
}

TEST_CASE(
    "shown descendant creation copies its own model presence", "[world][model_bounds][shown]"
) {
    world w;
    auto& pose = w.add_system<visual_pose_system>(tick_stage::intent);
    const entity parent =
        w.create().with<transform_component>().with<hierarchy_component>().get_entity();
    const entity child = make_model(w, "presence_descendant");
    w.modify(child).with<hierarchy_component>();
    w.system<hierarchy_system>().set_parent(child, parent);
    w.step();
    pose.move(parent);
    w.step();
    w.update(1.0F / 120.0F);

    REQUIRE_FALSE(w.get<moving_transform_component>(parent).model_present);
    REQUIRE(w.get<moving_transform_component>(child).model_present);
    const auto& bounds = w.get<model_bounds_component>(child);
    require_same(
        bounds.shown_bounds,
        corner_bounds(
            bounds.local_bounds,
            model_matrix(shown_matrix_of(w, child), w.get<model_component>(child))
        )
    );
}

TEST_CASE(
    "legacy spatial proxies follow cleared models and removed transforms", "[world][model_bounds]"
) {
    world w;
    const entity ent = make_model(w, "legacy_lifecycle");
    const auto model = w.get<model_component>(ent).resource;
    w.modify(ent).with(spatial_component{.layer = spatial_layer::prop});
    w.step();
    auto& queries = w.system<spatial_system>();
    const spatial::ray ray{{2.0F, 3.0F, -10.0F}, {2.0F, 3.0F, 20.0F}};
    std::vector<entity> found;
    queries.query_all(ray, found, spatial_layer::prop);
    REQUIRE(std::ranges::contains(found, ent));

    w.edit<model_component>(ent).set_model(nullptr);
    w.step();
    queries.query_all(ray, found, spatial_layer::prop);
    REQUIRE_FALSE(std::ranges::contains(found, ent));
    require_same(w.get<spatial_bounds_component>(ent).bounds, {});

    w.edit<model_component>(ent).set_model(model);
    w.step();
    queries.query_all(ray, found, spatial_layer::prop);
    REQUIRE(std::ranges::contains(found, ent));

    w.modify(ent).without<transform_component>();
    w.step();
    queries.query_all(ray, found, spatial_layer::prop);
    REQUIRE_FALSE(std::ranges::contains(found, ent));
    require_same(w.get<spatial_bounds_component>(ent).bounds, {});
}

TEST_CASE(
    "clearing a model retains its independent legacy collider", "[world][model_bounds]"
) {
    world w;
    const entity ent = make_model(w, "legacy_body_remains");
    w.modify(ent).with(spatial_component{.layer = spatial_layer::prop}).with<collider_component>();
    w.edit<collider_component>(ent).set_body({10.0F, 10.0F, 10.0F}, {});
    w.step();
    w.edit<model_component>(ent).set_model(nullptr);
    w.step();

    std::vector<entity> found;
    w.system<spatial_system>().query_all(
        spatial::ray{{2.0F, 3.0F, -10.0F}, {2.0F, 3.0F, 20.0F}}, found, spatial_layer::prop
    );
    REQUIRE(std::ranges::contains(found, ent));
    require_same(
        w.get<spatial_bounds_component>(ent).bounds, {{-5.0F, -5.0F, -5.0F}, {5.0F, 5.0F, 5.0F}}
    );
}
