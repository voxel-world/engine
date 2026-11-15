#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

import std;

import vw.core;
import vw.world.content;
import vw.world;

using namespace vw;
using namespace vw::ecs;

namespace {

struct collider_fixture final {
    world w;
    voxel_registry voxel_types;
    vw::content::model_library library{w.resource<vw::content::model_registry>(), voxel_types, "."};
    component_registry codecs;

    [[nodiscard]] auto layer(
        std::string_view name
    ) -> layer_mask {
        return w.resource<layer_table>().ensure(name);
    }

    [[nodiscard]] auto node() -> entity {
        return w.create().with<hierarchy_component>().with<transform_component>().get_entity();
    }
};

}  // namespace

TEST_CASE(
    "boxes are added, replaced and removed by name", "[collider]"
) {
    collider_fixture f;
    const auto ent = f.node();

    REQUIRE(f.w.try_edit<collider_component>(ent) == nullptr);

    f.w.modify(ent).with<collider_component>();
    f.w.edit<ecs::collider_component>(ent).add_box(
        {.name = "blade", .size = {2.0F, 19.0F, 5.0F}, .layers = f.layer("hitbox")}
    );
    f.w.edit<ecs::collider_component>(ent).add_box({.name = "pommel"});
    f.w.edit<ecs::collider_component>(ent).add_box({.name = "blade", .size = {9.0F, 9.0F, 9.0F}});

    const auto& held = f.w.get<collider_component>(ent);
    REQUIRE(held.boxes.size() == 2);
    REQUIRE(held.find("blade")->size.y == 19.0F);
    REQUIRE(held.find("guard") == nullptr);

    f.w.edit<ecs::collider_component>(ent).set_box("pommel", {.name = "blade"});
    REQUIRE(held.find("pommel") != nullptr);

    f.w.edit<ecs::collider_component>(ent).set_box(
        "pommel", {.name = "knob", .position = {0.0F, -3.0F, 0.0F}}
    );
    REQUIRE(held.find("pommel") == nullptr);
    REQUIRE(held.find("knob")->position.y == -3.0F);

    f.w.edit<ecs::collider_component>(ent).remove_box("blade");
    REQUIRE(held.boxes.size() == 1);
    REQUIRE(held.find("blade") == nullptr);
}

TEST_CASE(
    "a layer table names the engine layers first and gives new names the next bits", "[collider]"
) {
    layer_table table;
    REQUIRE(table.bit("terrain") == spatial_layer::terrain);
    REQUIRE(table.bit("solid") == spatial_layer::solid);
    REQUIRE(table.bit("hitbox") == 0);

    const layer_mask hitbox = table.ensure("hitbox");
    REQUIRE(hitbox == 1U << builtin_layers.size());
    REQUIRE(table.ensure("hitbox") == hitbox);
    REQUIRE(table.mask_of("solid hitbox nowhere") == (spatial_layer::solid | hitbox));
    REQUIRE(table.words_of(spatial_layer::solid | hitbox) == "solid hitbox");
}

TEST_CASE(
    "a layer table reads its names from data and stops at the bit count", "[collider]"
) {
    const auto read = layer_table::parse(R"({"layers": ["limb", "hurtbox", "limb"]})");
    REQUIRE(read.has_value());
    REQUIRE(read->names().size() == builtin_layers.size() + 2);
    REQUIRE(read->bit("hurtbox") == 1U << (builtin_layers.size() + 1));

    REQUIRE_FALSE(layer_table::parse(R"({"layers": ["two words"]})").has_value());
    REQUIRE_FALSE(layer_table::parse(R"({"layers": 3})").has_value());

    layer_table full;
    for (uint32 at = 0; full.names().size() < most_layers; ++at) {
        REQUIRE(full.ensure(std::format("extra_{}", at)) != 0);
    }
    REQUIRE(full.ensure("one_too_many") == 0);
}

TEST_CASE(
    "boxes on a node survive a write to a prefab and a read back", "[collider]"
) {
    collider_fixture f;
    const auto written = f.node();
    f.w.modify(written).with(
        collider_component{{
            collider_box{
                .name     = "blade",
                .position = {-0.5F, 13.5F, 0.0F},
                .rotation = math::euler_to_quat({0.0F, 0.0F, 0.5F}),
                .size     = {2.0F, 19.0F, 5.0F},
                .layers   = f.layer("hitbox"),
            },
            collider_box{
                .name   = "plate",
                .size   = {2.0F, 16.0F, 10.0F},
                .layers = f.layer("hurtbox") | f.layer("hitbox"),
            },
            collider_box{.name = "idle"},
        }}
    );

    vw::content::vox_entity_data data;
    extract_node(f.w, written, data, f.codecs);

    const auto* blade = data.find("collider");
    REQUIRE(blade != nullptr);
    REQUIRE(blade->value == "blade");
    REQUIRE(blade->prop("layers") == "hitbox");
    REQUIRE(blade->prop("flags").empty());
    REQUIRE(blade->prop("size") == "2 19 5");

    const auto read = f.node();
    apply_node(f.w, read, data, f.library, f.codecs);

    const auto& held = f.w.get<collider_component>(read);
    REQUIRE(held.boxes.size() == 3);
    REQUIRE(held.find("blade")->position.y == Catch::Approx(13.5F));
    REQUIRE(held.find("blade")->size.y == Catch::Approx(19.0F));
    REQUIRE(held.find("blade")->layers == f.layer("hitbox"));
    REQUIRE(
        math::quat_to_euler(held.find("blade")->rotation).z == Catch::Approx(0.5F).margin(1.0e-4F)
    );
    REQUIRE(held.find("plate")->layers == (f.layer("hurtbox") | f.layer("hitbox")));
    REQUIRE(held.find("idle")->layers == spatial_layer::none);
}

TEST_CASE(
    "the first solid box is the body, and set_body keeps one box named body", "[collider]"
) {
    collider_fixture f;
    const auto ent = f.node();
    f.w.modify(ent).with<collider_component>();

    f.w.edit<ecs::collider_component>(ent).add_box({.name = "fist", .layers = f.layer("hitbox")});
    REQUIRE(f.w.get<collider_component>(ent).body() == nullptr);
    REQUIRE(body_box_of(f.w, ent) == nullptr);

    f.w.edit<ecs::collider_component>(ent).set_body({10.0F, 27.0F, 10.0F}, {0.0F, 13.5F, 0.0F});
    f.w.edit<ecs::collider_component>(ent).set_body({12.0F, 28.0F, 12.0F}, {0.0F, 14.0F, 0.0F});
    const auto& held = f.w.get<collider_component>(ent);
    REQUIRE(held.boxes.size() == 2);
    REQUIRE(held.body() == held.find(collider_component::body_name));
    REQUIRE(held.body()->size == vec3f{12.0F, 28.0F, 12.0F});
    REQUIRE(held.body()->position == vec3f{0.0F, 14.0F, 0.0F});
    REQUIRE(held.body()->layers == spatial_layer::solid);

    f.w.edit<ecs::collider_component>(ent).passable      = true;
    f.w.edit<ecs::collider_component>(ent).collides_with = spatial_layer::fixture;
    REQUIRE(held.passable);
    REQUIRE(held.collides_with == spatial_layer::fixture);
}

TEST_CASE(
    "a solid box is written as a word and read back", "[collider]"
) {
    collider_fixture f;
    const auto written = f.node();
    f.w.modify(written).with(
        collider_component{{
            collider_box{
                .name   = "body",
                .size   = {15.0F, 11.0F, 11.0F},
                .layers = spatial_layer::solid | f.layer("hurtbox")
            },
        }}
    );

    vw::content::vox_entity_data data;
    extract_node(f.w, written, data, f.codecs);
    REQUIRE(data.find("collider")->prop("layers") == "solid hurtbox");

    const auto read = f.node();
    apply_node(f.w, read, data, f.library, f.codecs);
    REQUIRE(f.w.get<collider_component>(read).body()->size.x == Catch::Approx(15.0F));
}

TEST_CASE(
    "a prefab from before the rename still gives its boxes", "[collider]"
) {
    collider_fixture f;
    vw::content::vox_entity_data data;
    data.add("hitbox", "blade").set_prop("size", "2 19 5").set_prop("flags", "deals_hits");

    const auto read = f.node();
    apply_node(f.w, read, data, f.library, f.codecs);
    const auto* blade = f.w.get<collider_component>(read).find("blade");
    REQUIRE(blade != nullptr);
    REQUIRE(blade->layers == f.layer("hitbox"));
    REQUIRE(blade->size.y == Catch::Approx(19.0F));
}

TEST_CASE(
    "the old flags of a box read as the layers that replaced them", "[collider]"
) {
    collider_fixture f;
    vw::content::vox_entity_data data;
    data.add("collider", "body").set_prop("flags", "solid takes_hits deals_hits");

    const auto read = f.node();
    apply_node(f.w, read, data, f.library, f.codecs);
    const auto* body = f.w.get<collider_component>(read).find("body");
    REQUIRE(body != nullptr);
    REQUIRE(body->layers == (spatial_layer::solid | f.layer("hurtbox") | f.layer("hitbox")));
}

TEST_CASE(
    "a layer the table does not know yet is kept by name", "[collider]"
) {
    collider_fixture f;
    vw::content::vox_entity_data data;
    data.add("collider", "web").set_prop("layers", "sticky");

    const auto read = f.node();
    apply_node(f.w, read, data, f.library, f.codecs);
    REQUIRE(f.w.get<collider_component>(read).find("web")->layers == f.layer("sticky"));
}
