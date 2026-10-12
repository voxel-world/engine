#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

import std;

import vw.core;
import vw.asset;
import vw.ecs;
import vw.world;
import vw.game;
import vw.ui;

using namespace vw;

namespace {

struct ring {
    job_system jobs;
    ecs::world world;
    asset::vox_parser_plain parser;
    asset::model_library library{
        world.resource<asset::model_registry>(), world.voxel_types(), VW_ASSET_DIR
    };
    asset::asset_storage assets{parser, library};
    ecs::entity fighter;

    ring() {
        assets.load_prefab("p_humanoid", asset::asset_ref{"prefabs/p_humanoid.vox"});
        assets.load_prefab("p_sword", asset::asset_ref{"prefabs/p_sword.vox"});
        assets.load_prefab("p_shield", asset::asset_ref{"prefabs/p_shield.vox"});
        assets.load_prefab("p_bow", asset::asset_ref{"prefabs/p_bow.vox"});
        assets.load_prefab("p_arrow", asset::asset_ref{"prefabs/p_arrow.vox"});
        game::install_systems(world, assets);
        fighter = world.system<game::fighter_system>().spawn();
    }

    [[nodiscard]] auto panel() const -> game::combat_panel {
        return game::read_combat_panel(world, fighter);
    }
};

auto drawn(const game::combat_panel& shown) -> std::vector<ui::quad> {
    std::ifstream file{std::string{VW_ASSET_DIR} + "/ui/ui.json", std::ios::binary};
    const std::string layout{std::istreambuf_iterator<char>{file}, std::istreambuf_iterator<char>{}};
    const auto atlas = *ui::atlas::parse(layout);
    ui::canvas canvas;
    canvas.begin(atlas, ui::screen::fit({640.0F, 360.0F}));
    game::draw_combat_panel(canvas, {.atlas = &atlas}, shown);
    return {canvas.quads().begin(), canvas.quads().end()};
}

auto covers(const ui::quad& one, vec2f low, vec2f high) -> bool {
    return one.low == low && one.high == high;
}

}  // namespace

// см. docs/ui.md#нижняя-панель
TEST_CASE("a fighter without a class shows health and no abilities", "[game][hud]") {
    ring stand;
    const auto shown = stand.panel();

    CHECK(shown.health > 0);
    CHECK(shown.health == shown.max_health);
    CHECK(shown.resource == game::resource_kind::none);
    for (const auto& card : shown.abilities) {
        CHECK_FALSE(card.held);
    }
}

TEST_CASE("a warrior holds three abilities priced in rage he does not have yet", "[game][hud]") {
    ring stand;
    stand.world.system<game::fighter_system>().become(stand.fighter, game::class_kind::warrior);
    const auto shown = stand.panel();

    CHECK(shown.resource == game::resource_kind::rage);
    CHECK(shown.resource_value == 0.0F);
    CHECK(shown.resource_max > 0.0F);
    REQUIRE(shown.abilities[0].held);
    REQUIRE(shown.abilities[1].held);
    REQUIRE(shown.abilities[2].held);
    CHECK(shown.abilities[0].cost == game::sword_tuning{}.whirl_cost);
    CHECK(shown.abilities[1].cost == game::sword_tuning{}.pommel_cost);
    CHECK_FALSE(shown.abilities[0].affordable);
    CHECK(shown.abilities[2].cost < 0.0F);
    CHECK(shown.abilities[2].affordable);
    CHECK(shown.most_dodge_charges >= 1);
    CHECK(shown.dodge_charges == shown.most_dodge_charges);
}

TEST_CASE("a paid ability counts its cooldown down against the whole of it", "[game][hud]") {
    ring stand;
    stand.world.system<game::fighter_system>().become(stand.fighter, game::class_kind::archer);
    auto& resources = stand.world.system<game::resource_system>();

    const auto before = stand.panel();
    CHECK(before.resource == game::resource_kind::energy);
    REQUIRE(before.abilities[0].held);
    CHECK(before.abilities[0].affordable);
    CHECK_FALSE(before.abilities[0].is_cooling());
    CHECK(before.abilities[0].share_left() == 0.0F);

    REQUIRE(resources.pay(stand.fighter, game::ability_slot::first, before.abilities[0].cost, 4.0F));
    const auto paid = stand.panel();
    CHECK(paid.resource_value == Catch::Approx(before.resource_value - before.abilities[0].cost));
    CHECK(paid.abilities[0].is_cooling());
    CHECK(paid.abilities[0].seconds_full == 4.0F);
    CHECK(paid.abilities[0].share_left() == 1.0F);
    CHECK_FALSE(paid.abilities[1].is_cooling());

    resources.update(1.0F);
    const auto later = stand.panel();
    CHECK(later.abilities[0].seconds_left == Catch::Approx(3.0F));
    CHECK(later.abilities[0].share_left() == Catch::Approx(0.75F));

    resources.update(5.0F);
    CHECK_FALSE(stand.panel().abilities[0].is_cooling());
}

TEST_CASE("the panel puts health left of the resource and slots under them", "[game][hud]") {
    game::combat_panel shown;
    shown.health         = 50;
    shown.max_health     = 100;
    shown.resource       = game::resource_kind::rage;
    shown.resource_value = 100.0F;
    shown.resource_max   = 100.0F;

    const auto quads = drawn(shown);
    const auto spread = [&](vec2f sheet_low, vec2f sheet_high) {
        ui::rect over{{1.0e9F, 1.0e9F}, {-1.0e9F, -1.0e9F}};
        for (const ui::quad& one : quads) {
            const vec2f from{one.uv_low.x * 128.0F, one.uv_low.y * 64.0F};
            const vec2f to{one.uv_high.x * 128.0F, one.uv_high.y * 64.0F};
            if (from.x >= sheet_low.x && from.y >= sheet_low.y && to.x <= sheet_high.x && to.y <= sheet_high.y) {
                over.low  = {std::min(over.low.x, one.low.x), std::min(over.low.y, one.low.y)};
                over.high = {std::max(over.high.x, one.high.x), std::max(over.high.y, one.high.y)};
            }
        }
        return over;
    };

    CHECK(spread({72.0F, 0.0F}, {76.0F, 10.0F}) == ui::rect{{261.0F, 304.0F}, {288.0F, 318.0F}});
    CHECK(spread({80.0F, 0.0F}, {84.0F, 10.0F}) == ui::rect{{325.0F, 304.0F}, {379.0F, 318.0F}});
    CHECK(std::ranges::none_of(quads, [](const ui::quad& one) { return one.high.y > 360.0F; }));
    CHECK(std::ranges::none_of(quads, [](const ui::quad& one) { return one.sheet == ui::sheet_kind::glyphs; }));
}

TEST_CASE("a cooling slot is veiled from the bottom by the share of the wait left", "[game][hud]") {
    game::combat_panel shown;
    shown.max_health   = 1;
    shown.abilities[1] = {.cost = 20.0F, .seconds_left = 1.0F, .seconds_full = 4.0F, .held = true};

    const auto quads = drawn(shown);
    CHECK(std::ranges::any_of(quads, [](const ui::quad& one) {
        return covers(one, {312.0F, 340.0F}, {328.0F, 344.0F});
    }));

    shown.abilities[1].seconds_left = 0.0F;
    const auto ready = drawn(shown);
    CHECK(ready.size() + 1 == quads.size());
}

TEST_CASE("dodge charges fill a bar left of the slots, and a full bar is hidden", "[game][hud]") {
    game::combat_panel shown;
    shown.max_health           = 1;
    shown.most_dodge_charges   = 3;
    shown.dodge_charges        = 1;
    shown.dodge_recharge_share = 1.0F / 3.0F;

    const auto quads = drawn(shown);
    CHECK(std::ranges::any_of(quads, [](const ui::quad& one) {
        return covers(one, {246.0F, 335.0F}, {250.0F, 337.0F});
    }));
    CHECK(std::ranges::any_of(quads, [](const ui::quad& one) {
        return covers(one, {256.0F, 335.0F}, {257.0F, 337.0F});
    }));
    CHECK(std::ranges::none_of(quads, [](const ui::quad& one) {
        return one.low.x == 266.0F && one.uv_low.x == 0.75F;
    }));
    CHECK(std::ranges::any_of(quads, [](const ui::quad& one) {
        return covers(one, {227.0F, 330.0F}, {242.0F, 342.0F});
    }));

    shown.dodge_charges = 3;
    const auto full = drawn(shown);
    CHECK(full.size() < quads.size());
    CHECK(std::ranges::none_of(full, [](const ui::quad& one) { return one.high.x <= 272.0F; }));
}
