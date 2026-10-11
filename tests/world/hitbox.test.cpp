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

struct hitbox_fixture final {
    world w;
    voxel_registry voxel_types;
    asset::model_library library{w.resource<asset::model_registry>(), voxel_types, "."};
    component_registry codecs;

    [[nodiscard]] auto node() -> entity {
        return w.create().with<hierarchy_component>().with<transform_component>().get_entity();
    }
};

}  // namespace

// см. docs/ENGINE.md#коробки-попаданий
TEST_CASE("boxes are added, replaced and removed by name", "[hitbox]") {
    hitbox_fixture f;
    const auto ent = f.node();
    auto& boxes    = f.w.system<hitbox_system>();

    boxes.modify(ent).add_box({.name = "blade"});
    REQUIRE_FALSE(f.w.has<hitbox_component>(ent));

    f.w.modify(ent).with<hitbox_component>();
    boxes.modify(ent)
        .add_box({.name = "blade", .size = {2.0F, 19.0F, 5.0F}, .flags = hitbox_flags::deals_hits})
        .add_box({.name = "pommel"})
        .add_box({.name = "blade", .size = {9.0F, 9.0F, 9.0F}});

    const auto& held = f.w.get<hitbox_component>(ent);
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

TEST_CASE("the flags of a box say whether it takes hits, deals them, or both", "[hitbox]") {
    const auto both = hitbox_flags::takes_hits | hitbox_flags::deals_hits;
    REQUIRE(has_flag(both, hitbox_flags::takes_hits));
    REQUIRE(has_flag(both, hitbox_flags::deals_hits));
    REQUIRE_FALSE(has_flag(hitbox_flags::takes_hits, hitbox_flags::deals_hits));
    REQUIRE_FALSE(has_flag(hitbox_flags::none, hitbox_flags::takes_hits));
}

TEST_CASE("boxes on a node survive a write to a prefab and a read back", "[hitbox]") {
    hitbox_fixture f;
    const auto written = f.node();
    f.w.modify(written).with(hitbox_component{{
        hitbox{
            .name     = "blade",
            .position = {-0.5F, 13.5F, 0.0F},
            .rotation = math::euler_to_quat({0.0F, 0.0F, 0.5F}),
            .size     = {2.0F, 19.0F, 5.0F},
            .flags    = hitbox_flags::deals_hits,
        },
        hitbox{
            .name  = "plate",
            .size  = {2.0F, 16.0F, 10.0F},
            .flags = hitbox_flags::takes_hits | hitbox_flags::deals_hits,
        },
        hitbox{.name = "idle"},
    }});

    asset::vox_entity_data data;
    extract_node(f.w, written, data, f.codecs);

    const auto* blade = data.find("hitbox");
    REQUIRE(blade != nullptr);
    REQUIRE(blade->value == "blade");
    REQUIRE(blade->prop("flags") == "deals_hits");
    REQUIRE(blade->prop("size") == "2 19 5");

    const auto read = f.node();
    apply_node(f.w, read, data, f.library, f.codecs);

    const auto& held = f.w.get<hitbox_component>(read);
    REQUIRE(held.get_boxes().size() == 3);
    REQUIRE(held.find("blade")->position.y == Catch::Approx(13.5F));
    REQUIRE(held.find("blade")->size.y == Catch::Approx(19.0F));
    REQUIRE(held.find("blade")->flags == hitbox_flags::deals_hits);
    REQUIRE(math::quat_to_euler(held.find("blade")->rotation).z == Catch::Approx(0.5F).margin(1.0e-4F));
    REQUIRE(held.find("plate")->flags == (hitbox_flags::takes_hits | hitbox_flags::deals_hits));
    REQUIRE(held.find("idle")->flags == hitbox_flags::none);
}
