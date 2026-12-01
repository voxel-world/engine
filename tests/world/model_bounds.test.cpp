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
    world& w
) -> entity {
    auto draft = vw::content::model_draft::create({4, 6, 8}).value();
    draft.fill(color_ids::green[4]).value();
    const entity ent = w.create().with<transform_component>().with<model_component>().get_entity();
    w.system<model_system>().replace_content(ent, std::move(draft)).value();
    return ent;
}

TEST_CASE(
    "a late transform removal survives the end of frame change reset", "[world][model-bounds]"
) {
    world w;
    const entity ent = make_model(w);
    w.step();
    REQUIRE(w.get<model_bounds_component>(ent).valid);
    w.update(0.0F);
    w.modify(ent).without<transform_component>();
    w.update(0.0F);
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
    w.system<model_system>()
        .edit(ent, [](auto& edit) { return edit.set_pivot({2.0F, 1.0F, 3.0F}); })
        .value();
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
    w.system<model_system>()
        .edit(ent, [](auto& edit) { return edit.set_pivot({1.0F, 2.0F, 0.0F}); })
        .value();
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
    w.system<model_system>()
        .replace_content(ent, vw::content::model_draft::create({10, 2, 3}).value())
        .value();
    w.system<model_system>().refresh_bounds();
    REQUIRE(w.get<model_bounds_component>(ent).local_bounds.max.x == 10.0F);
    REQUIRE(w.get<model_bounds_component>(ent).revision > revision);

    w.system<model_system>().clear(ent).value();
    w.system<model_system>().refresh_bounds();
    REQUIRE_FALSE(w.get<model_bounds_component>(ent).valid);
}

TEST_CASE(
    "in place model identity and dimensions refresh the bounds revision", "[world][model_bounds]"
) {
    world w;
    const entity ent = make_model(w);
    w.step();
    const auto id         = w.get<model_component>(ent).handle.id();
    const uint64 revision = w.get<model_bounds_component>(ent).revision;
    w.system<model_system>()
        .replace_content(ent, vw::content::model_draft::create({17, 5, 2}).value())
        .value();
    w.system<model_system>().refresh_bounds();
    REQUIRE(w.get<model_component>(ent).handle.id() == id);
    REQUIRE(w.get<model_bounds_component>(ent).local_bounds.max.x == 17.0F);
    REQUIRE(w.get<model_bounds_component>(ent).revision > revision);

    const uint64 replaced = w.get<model_bounds_component>(ent).revision;
    w.system<model_system>()
        .edit(ent, [](auto& edit) { return edit.set_voxel({0, 0, 0}, color_ids::green[4]); })
        .value();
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
    w.system<model_system>()
        .edit(ent, [](auto& edit) { return edit.set_pivot({2.0F, 3.0F, 4.0F}); })
        .value();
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
    "a private edit preserves shared static bounds through rebind and removal",
    "[world][model_bounds]"
) {
    world w;
    auto& models = w.system<model_system>();
    const auto shared =
        models.publish_static(vw::content::model_draft::create({4, 6, 8}).value()).value();
    const auto first  = w.create().with<transform_component>().get_entity();
    const auto second = w.create().with<transform_component>().get_entity();
    REQUIRE(models.assign_static(first, shared));
    REQUIRE(models.assign_static(second, shared));
    w.step();
    const auto revision = w.get<model_bounds_component>(second).revision;
    REQUIRE(models.assign_copy(first, shared));
    REQUIRE(models.edit(first, [](auto& edit) { return edit.set_pivot({1.0F, 2.0F, 3.0F}); }));
    models.refresh_bounds();
    REQUIRE(w.get<model_bounds_component>(second).revision == revision);
    require_same(w.get<model_bounds_component>(first).tick_bounds, {{-2, -3, -4}, {4, 5, 6}});
    require_same(w.get<model_bounds_component>(second).tick_bounds, {{-1, -1, -1}, {5, 7, 9}});
    const auto prior = w.get<model_component>(first).handle;
    REQUIRE(models.assign_static(first, shared));
    REQUIRE_FALSE(prior.valid());
    w.destroy(second);
    models.refresh_bounds();
    require_same(w.get<model_bounds_component>(first).tick_bounds, {{-1, -1, -1}, {5, 7, 9}});
}

TEST_CASE(
    "model ownership survives dense slot deletion and reuse", "[world][model_bounds]"
) {
    world w;
    auto& models = w.system<model_system>();
    std::array<entity, 48> entities;
    for (auto& ent : entities) {
        ent = make_model(w);
    }
    w.step();
    for (std::size_t i = 0; i < entities.size(); i += 2) {
        auto stale = w.get<model_component>(entities[i]).handle;
        w.destroy(entities[i]);
        entities[i] = make_model(w);
        REQUIRE_FALSE(stale.valid());
    }
    for (std::size_t i = 0; i < entities.size(); ++i) {
        REQUIRE(models.edit(entities[i], [i](auto& edit) {
            return edit.set_pivot({static_cast<float32>(i), 0.0F, 0.0F});
        }));
    }
    models.refresh_bounds();
    for (std::size_t i = 0; i < entities.size(); ++i) {
        REQUIRE(
            w.get<model_bounds_component>(entities[i]).tick_bounds.min.x ==
            Approx(-static_cast<float32>(i) - 1.0F)
        );
    }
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

    w.system<model_system>().clear(ent).value();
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
    w.system<model_system>()
        .edit(ent, [](auto& edit) { return edit.set_pivot({1.0F, 2.0F, 3.0F}); })
        .value();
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
    const entity original = make_model(w);
    const auto shared     = w.get<model_component>(original).handle;
    const entity removed  = make_model(w);
    w.step();
    w.update(0.0F);
    w.edit<model_component>(removed).visible = false;
    w.destroy(removed);
    const entity recycled =
        w.create().with<transform_component>().with<model_component>().get_entity();
    REQUIRE(recycled.index == removed.index);
    REQUIRE(recycled != removed);
    w.system<model_system>().assign_copy(recycled, shared).value();
    w.system<model_system>()
        .edit(recycled, [](auto& edit) { return edit.set_pivot({1.0F, 2.0F, 3.0F}); })
        .value();
    w.system<model_system>().refresh_bounds();
    const auto expected = corner_bounds(
        {{}, {4.0F, 6.0F, 8.0F}},
        model_matrix(world_matrix_of(w, original), w.get<model_component>(original))
    );
    require_same(w.get<model_bounds_component>(original).tick_bounds, expected);
    REQUIRE(std::ranges::contains(w.changed<model_bounds_component>(), recycled));
    REQUIRE(w.get<model_bounds_component>(recycled).tick_bounds.min.x == -2.0F);
}

TEST_CASE(
    "transform writer queues bounds of modeled descendants of unmodeled parents",
    "[world][model_bounds]"
) {
    world w;
    const entity parent =
        w.create().with<transform_component>().with<hierarchy_component>().get_entity();
    const entity child = make_model(w);
    w.modify(child).with<hierarchy_component>();
    w.system<hierarchy_system>().set_parent(child, parent);
    w.step();
    w.update(0.0F);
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
    auto draft       = vw::content::model_draft::create({4, 6, 8}).value();
    w.system<model_system>().replace_content(ent, std::move(draft)).value();
    REQUIRE(w.get<world_transform_component>(ent).model_present);
    w.step();
    pose.move(ent);
    w.step();
    REQUIRE(w.get<moving_transform_component>(ent).model_present);

    w.edit<model_component>(ent).visible = false;
    w.system<model_system>().refresh_bounds();
    REQUIRE(w.get<world_transform_component>(ent).model_present);
    REQUIRE(w.get<moving_transform_component>(ent).model_present);
    w.system<model_system>().clear(ent).value();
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
    const entity child = make_model(w);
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
    const entity ent = make_model(w);
    const auto model = w.system<model_system>().capture(ent).value();
    w.modify(ent).with(spatial_component{.layer = spatial_layer::prop});
    w.step();
    auto& queries = w.system<spatial_system>();
    const spatial::ray ray{{2.0F, 3.0F, -10.0F}, {2.0F, 3.0F, 20.0F}};
    std::vector<entity> found;
    queries.query_all(ray, found, spatial_layer::prop);
    REQUIRE(std::ranges::contains(found, ent));

    w.system<model_system>().clear(ent).value();
    w.step();
    queries.query_all(ray, found, spatial_layer::prop);
    REQUIRE_FALSE(std::ranges::contains(found, ent));
    require_same(w.get<spatial_bounds_component>(ent).bounds, {});

    w.system<model_system>().restore(ent, model).value();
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
    const entity ent = make_model(w);
    w.modify(ent).with(spatial_component{.layer = spatial_layer::prop}).with<collider_component>();
    w.edit<collider_component>(ent).set_body({10.0F, 10.0F, 10.0F}, {});
    w.step();
    w.system<model_system>().clear(ent).value();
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
