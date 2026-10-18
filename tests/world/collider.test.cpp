#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

import std;

import vw.core;
import vw.asset;
import vw.ecs;
import vw.world;

using namespace vw;
using namespace vw::ecs;

namespace {

struct collider_fixture final {
    world w;
    voxel_registry voxel_types;
    asset::model_library library{w.resource<asset::model_registry>(), voxel_types, "."};
    component_registry codecs;

    [[nodiscard]] auto node() -> entity {
        return w.create().with<hierarchy_component>().with<transform_component>().get_entity();
    }
};

}  // namespace

// см. docs/ENGINE.md#коллайдер
TEST_CASE("boxes are added, replaced and removed by name", "[collider]") {
    collider_fixture f;
    const auto ent = f.node();
    auto& boxes    = f.w.system<collider_system>();

    boxes.modify(ent).add_box({.name = "blade"});
    REQUIRE_FALSE(f.w.has<collider_component>(ent));

    f.w.modify(ent).with<collider_component>();
    boxes.modify(ent)
        .add_box({.name = "blade", .size = {2.0F, 19.0F, 5.0F}, .flags = collider_flags::deals_hits})
        .add_box({.name = "pommel"})
        .add_box({.name = "blade", .size = {9.0F, 9.0F, 9.0F}});

    const auto& held = f.w.get<collider_component>(ent);
    REQUIRE(held.get_boxes().size() == 2);
    REQUIRE(held.find("blade")->size.y == 19.0F);
    REQUIRE(held.find("guard") == nullptr);

    boxes.modify(ent).set_box("pommel", {.name = "blade"});
    REQUIRE(held.find("pommel") != nullptr);

    boxes.modify(ent).set_box("pommel", {.name = "knob", .position = {0.0F, -3.0F, 0.0F}});
    REQUIRE(held.find("pommel") == nullptr);
    REQUIRE(held.find("knob")->position.y == -3.0F);

    boxes.modify(ent).remove_box("blade");
    REQUIRE(held.get_boxes().size() == 1);
    REQUIRE(held.find("blade") == nullptr);
}

TEST_CASE("the flags of a box say whether it takes hits, deals them, or both", "[collider]") {
    const auto both = collider_flags::takes_hits | collider_flags::deals_hits;
    REQUIRE(has_flag(both, collider_flags::takes_hits));
    REQUIRE(has_flag(both, collider_flags::deals_hits));
    REQUIRE_FALSE(has_flag(collider_flags::takes_hits, collider_flags::deals_hits));
    REQUIRE_FALSE(has_flag(collider_flags::none, collider_flags::takes_hits));
}

TEST_CASE("boxes on a node survive a write to a prefab and a read back", "[collider]") {
    collider_fixture f;
    const auto written = f.node();
    f.w.modify(written).with(collider_component{{
        collider_box{
            .name     = "blade",
            .position = {-0.5F, 13.5F, 0.0F},
            .rotation = math::euler_to_quat({0.0F, 0.0F, 0.5F}),
            .size     = {2.0F, 19.0F, 5.0F},
            .flags    = collider_flags::deals_hits,
        },
        collider_box{
            .name  = "plate",
            .size  = {2.0F, 16.0F, 10.0F},
            .flags = collider_flags::takes_hits | collider_flags::deals_hits,
        },
        collider_box{.name = "idle"},
    }});

    asset::vox_entity_data data;
    extract_node(f.w, written, data, f.codecs);

    const auto* blade = data.find("collider");
    REQUIRE(blade != nullptr);
    REQUIRE(blade->value == "blade");
    REQUIRE(blade->prop("flags") == "deals_hits");
    REQUIRE(blade->prop("size") == "2 19 5");

    const auto read = f.node();
    apply_node(f.w, read, data, f.library, f.codecs);

    const auto& held = f.w.get<collider_component>(read);
    REQUIRE(held.get_boxes().size() == 3);
    REQUIRE(held.find("blade")->position.y == Catch::Approx(13.5F));
    REQUIRE(held.find("blade")->size.y == Catch::Approx(19.0F));
    REQUIRE(held.find("blade")->flags == collider_flags::deals_hits);
    REQUIRE(math::quat_to_euler(held.find("blade")->rotation).z == Catch::Approx(0.5F).margin(1.0e-4F));
    REQUIRE(held.find("plate")->flags == (collider_flags::takes_hits | collider_flags::deals_hits));
    REQUIRE(held.find("idle")->flags == collider_flags::none);
}

TEST_CASE("the first solid box is the body, and set_body keeps one box named body", "[collider]") {
    collider_fixture f;
    const auto ent = f.node();
    f.w.modify(ent).with<collider_component>();
    auto& boxes = f.w.system<collider_system>();

    boxes.modify(ent).add_box({.name = "fist", .flags = collider_flags::deals_hits});
    REQUIRE(f.w.get<collider_component>(ent).get_body() == nullptr);
    REQUIRE(body_box_of(f.w, ent) == nullptr);

    boxes.modify(ent).set_body({10.0F, 27.0F, 10.0F}, {0.0F, 13.5F, 0.0F});
    boxes.modify(ent).set_body({12.0F, 28.0F, 12.0F}, {0.0F, 14.0F, 0.0F});
    const auto& held = f.w.get<collider_component>(ent);
    REQUIRE(held.get_boxes().size() == 2);
    REQUIRE(held.get_body() == held.find(collider_component::body_name));
    REQUIRE(held.get_body()->size == vec3f{12.0F, 28.0F, 12.0F});
    REQUIRE(held.get_body()->position == vec3f{0.0F, 14.0F, 0.0F});
    REQUIRE(held.get_body()->flags == collider_flags::solid);

    boxes.modify(ent).set_passable(true).set_collides_with(spatial_layer::fixture);
    REQUIRE(held.is_passable());
    REQUIRE(held.get_collides_with() == spatial_layer::fixture);
}

TEST_CASE("a solid box is written as a word and read back", "[collider]") {
    collider_fixture f;
    const auto written = f.node();
    f.w.modify(written).with(collider_component{{
        collider_box{.name = "body", .size = {15.0F, 11.0F, 11.0F}, .flags = collider_flags::solid | collider_flags::takes_hits},
    }});

    asset::vox_entity_data data;
    extract_node(f.w, written, data, f.codecs);
    REQUIRE(data.find("collider")->prop("flags") == "solid takes_hits");

    const auto read = f.node();
    apply_node(f.w, read, data, f.library, f.codecs);
    REQUIRE(f.w.get<collider_component>(read).get_body()->size.x == Catch::Approx(15.0F));
}

TEST_CASE("a prefab from before the rename still gives its boxes", "[collider]") {
    collider_fixture f;
    asset::vox_entity_data data;
    data.add("hitbox", "blade").set_prop("size", "2 19 5").set_prop("flags", "deals_hits");

    const auto read = f.node();
    apply_node(f.w, read, data, f.library, f.codecs);
    const auto* blade = f.w.get<collider_component>(read).find("blade");
    REQUIRE(blade != nullptr);
    REQUIRE(blade->flags == collider_flags::deals_hits);
    REQUIRE(blade->size.y == Catch::Approx(19.0F));
}
