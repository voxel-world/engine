#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

import std;

import vw.core;
import vw.gfx.window;
import vw.world.content;
import vw.world;
import vw.game;
import vw.game.client;
import vw.gfx;

using namespace vw;

namespace {

auto classes_of_game() -> const game::class_catalog& {
    static const game::class_catalog loaded = [] {
        auto read = game::class_catalog::load(std::string{VW_ASSET_DIR} + "/data/classes.json");
        REQUIRE(read.has_value());
        return std::move(*read);
    }();
    return loaded;
}

auto class_named(
    std::string_view id
) -> game::class_kind {
    const auto found = classes_of_game().find(id);
    REQUIRE(found.has_value());
    return *found;
}

struct ring {
    task_executor jobs;
    ecs::world world;
    vw::content::vox_parser_plain parser;
    vw::content::model_library library{
        world.system<vw::ecs::model_system>().store(), world.catalog(), VW_ASSET_DIR
    };
    vw::content::asset_storage assets{parser, library};
    ecs::entity fighter;

    ring() {
        assets.load_prefab("p_humanoid", vw::content::asset_ref{"prefabs/p_humanoid.vox"});
        assets.load_prefab("p_skeleton", vw::content::asset_ref{"prefabs/p_skeleton.vox"});
        assets.load_prefab("p_sword", vw::content::asset_ref{"prefabs/p_sword.vox"});
        assets.load_prefab("p_shield", vw::content::asset_ref{"prefabs/p_shield.vox"});
        assets.load_prefab("p_bow", vw::content::asset_ref{"prefabs/p_bow.vox"});
        assets.load_prefab("p_arrow", vw::content::asset_ref{"prefabs/p_arrow.vox"});
        gfx::install_presentation(world);
        client::install_systems(world, assets, {}, {}, {}, classes_of_game());
        fighter = world.system<game::fighter_system>().spawn();
    }

    [[nodiscard]] auto panel() const -> client::combat_panel {
        return client::read_combat_panel(world, fighter);
    }
};

auto drawn(
    const client::combat_panel& shown
) -> std::vector<ui::quad> {
    std::ifstream file{std::string{VW_ASSET_DIR} + "/ui/ui.json", std::ios::binary};
    const std::string layout{
        std::istreambuf_iterator<char>{file}, std::istreambuf_iterator<char>{}
    };
    const auto atlas = *ui::atlas::parse(layout);
    ui::canvas canvas;
    canvas.begin(atlas, ui::screen::fit({640.0F, 360.0F}));
    client::draw_combat_panel(canvas, {.atlas = &atlas}, shown);
    return {canvas.quads().begin(), canvas.quads().end()};
}

auto covers(
    const ui::quad& one, vec2f low, vec2f high
) -> bool {
    return one.low == low && one.high == high;
}

auto spread_of(
    const std::vector<ui::quad>& quads, vec2f sheet_low, vec2f sheet_high
) -> ui::rect {
    ui::rect over{{1.0e9F, 1.0e9F}, {-1.0e9F, -1.0e9F}};
    for (const ui::quad& one : quads) {
        const vec2f from{one.uv_low.x * 128.0F, one.uv_low.y * 128.0F};
        const vec2f to{one.uv_high.x * 128.0F, one.uv_high.y * 128.0F};
        if (one.sheet == ui::sheet_kind::atlas && from.x >= sheet_low.x && from.y >= sheet_low.y &&
            to.x <= sheet_high.x && to.y <= sheet_high.y) {
            over.low  = {std::min(over.low.x, one.low.x), std::min(over.low.y, one.low.y)};
            over.high = {std::max(over.high.x, one.high.x), std::max(over.high.y, one.high.y)};
        }
    }
    return over;
}

}  // namespace

TEST_CASE(
    "a fighter without a class shows health and no abilities", "[game][hud]"
) {
    ring stand;
    const auto shown = stand.panel();

    CHECK(shown.health > 0);
    CHECK(shown.health == shown.max_health);
    CHECK(shown.resource == game::resource_kind::none);
    for (const auto& card : shown.abilities) {
        CHECK_FALSE(card.held);
    }
}

TEST_CASE(
    "a warrior holds three abilities priced in rage he does not have yet", "[game][hud]"
) {
    ring stand;
    stand.world.system<game::fighter_system>().become(stand.fighter, class_named("warrior"));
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
    CHECK(shown.stamina_segments >= 1);
    CHECK(shown.stamina == static_cast<float32>(shown.stamina_segments));
}

TEST_CASE(
    "a paid ability counts its cooldown down against the whole of it", "[game][hud]"
) {
    ring stand;
    stand.world.system<game::fighter_system>().become(stand.fighter, class_named("archer"));
    auto& resources = stand.world.system<game::resource_system>();

    const auto before = stand.panel();
    CHECK(before.resource == game::resource_kind::energy);
    REQUIRE(before.abilities[0].held);
    CHECK(before.abilities[0].affordable);
    CHECK_FALSE(before.abilities[0].is_cooling());
    CHECK(before.abilities[0].share_left() == 0.0F);

    REQUIRE(
        resources.pay(stand.fighter, game::ability_slot::first, before.abilities[0].cost, 4.0F)
    );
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

TEST_CASE(
    "the panel puts health left of the resource and slots under them", "[game][hud]"
) {
    client::combat_panel shown;
    shown.health         = 50;
    shown.max_health     = 100;
    shown.resource       = game::resource_kind::rage;
    shown.resource_value = 100.0F;
    shown.resource_max   = 100.0F;

    const auto quads  = drawn(shown);
    const auto spread = [&](vec2f sheet_low, vec2f sheet_high) {
        ui::rect over{{1.0e9F, 1.0e9F}, {-1.0e9F, -1.0e9F}};
        for (const ui::quad& one : quads) {
            const vec2f from{one.uv_low.x * 128.0F, one.uv_low.y * 64.0F};
            const vec2f to{one.uv_high.x * 128.0F, one.uv_high.y * 64.0F};
            if (from.x >= sheet_low.x && from.y >= sheet_low.y && to.x <= sheet_high.x &&
                to.y <= sheet_high.y) {
                over.low  = {std::min(over.low.x, one.low.x), std::min(over.low.y, one.low.y)};
                over.high = {std::max(over.high.x, one.high.x), std::max(over.high.y, one.high.y)};
            }
        }
        return over;
    };

    CHECK(spread({72.0F, 0.0F}, {76.0F, 10.0F}) == ui::rect{{258.0F, 304.0F}, {286.0F, 318.0F}});
    CHECK(spread({80.0F, 0.0F}, {84.0F, 10.0F}) == ui::rect{{342.0F, 304.0F}, {396.0F, 318.0F}});
    CHECK(
        spread_of(quads, {108.0F, 16.0F}, {119.0F, 26.0F}) ==
        ui::rect{{242.0F, 306.0F}, {253.0F, 316.0F}}
    );
    CHECK(
        spread_of(quads, {92.0F, 104.0F}, {103.0F, 118.0F}) ==
        ui::rect{{326.0F, 304.0F}, {337.0F, 318.0F}}
    );
    CHECK(std::ranges::none_of(quads, [](const ui::quad& one) { return one.high.y > 360.0F; }));
    CHECK(std::ranges::none_of(quads, [](const ui::quad& one) {
        return one.sheet == ui::sheet_kind::glyphs;
    }));
}

TEST_CASE(
    "a cooling slot is veiled from the bottom by the share of the wait left", "[game][hud]"
) {
    client::combat_panel shown;
    shown.max_health   = 1;
    shown.abilities[1] = {.cost = 20.0F, .seconds_left = 1.0F, .seconds_full = 4.0F, .held = true};

    const auto quads = drawn(shown);
    CHECK(std::ranges::any_of(quads, [](const ui::quad& one) {
        return covers(one, {312.0F, 340.0F}, {328.0F, 344.0F});
    }));

    shown.abilities[1].seconds_left = 0.0F;
    const auto ready                = drawn(shown);
    CHECK(ready.size() + 1 == quads.size());
}

TEST_CASE(
    "stamina fills a bar of segments left of the slots, and a full bar is hidden", "[game][hud]"
) {
    client::combat_panel shown;
    shown.max_health       = 1;
    shown.stamina_segments = 3;
    shown.stamina          = 1.0F + (1.0F / 3.0F);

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

    shown.stamina   = 3.0F;
    const auto full = drawn(shown);
    CHECK(full.size() < quads.size());
    CHECK(std::ranges::none_of(full, [](const ui::quad& one) { return one.high.x <= 272.0F; }));
}

TEST_CASE(
    "a creature gets a mark only once a fight has touched it", "[game][hud]"
) {
    ring stand;
    auto& fighters          = stand.world.system<game::fighter_system>();
    auto& combat            = stand.world.system<game::combat_system>();
    const ecs::entity other = fighters.spawn(game::skeleton_recipe);

    std::vector<client::creature_mark> marks;
    client::read_creature_marks(stand.world, stand.fighter, marks);
    CHECK(marks.empty());

    combat.shield(other, 5.0F, 40.0F);
    client::read_creature_marks(stand.world, stand.fighter, marks);
    CHECK(marks.empty());

    REQUIRE(combat.hold_guard(other, true));
    client::read_creature_marks(stand.world, stand.fighter, marks);
    CHECK(marks.empty());

    REQUIRE(combat.break_guard(other));
    client::read_creature_marks(stand.world, stand.fighter, marks);
    REQUIRE(marks.size() == 1);
    CHECK(marks[0].has_guard);
    CHECK(marks[0].guard_broken);
    CHECK(marks[0].health_share == 1.0F);
    CHECK(marks[0].stunned);

    client::read_creature_marks(stand.world, other, marks);
    REQUIRE(marks.size() == 1);
    CHECK(marks[0].stunned);
    CHECK_FALSE(marks[0].has_bars);
}

TEST_CASE(
    "the own guard bar shows while the shield is up or worn", "[game][hud]"
) {
    ring stand;
    auto& combat = stand.world.system<game::combat_system>();
    CHECK_FALSE(stand.panel().guard_shown);

    combat.shield(stand.fighter, 5.0F, 40.0F);
    CHECK_FALSE(stand.panel().guard_shown);
    CHECK(stand.panel().guard_share == 1.0F);

    REQUIRE(combat.hold_guard(stand.fighter, true));
    CHECK(stand.panel().guard_shown);

    const auto calm = drawn(client::combat_panel{.max_health = 1});
    const auto held =
        drawn(client::combat_panel{.max_health = 1, .guard_share = 0.5F, .guard_shown = true});
    CHECK(held.size() > calm.size());
    CHECK(std::ranges::any_of(held, [](const ui::quad& one) {
        return covers(one, {298.0F, 296.0F}, {327.0F, 299.0F});
    }));
}

TEST_CASE(
    "open pockets stand left of the abilities and the whole row stays centred", "[game][hud]"
) {
    client::combat_panel shown;
    shown.max_health = 1;
    for (auto& card : shown.abilities) {
        card.held = true;
    }
    const auto row = [&](std::size_t open) {
        shown.pockets_open = open;
        return spread_of(drawn(shown), {24.0F, 0.0F}, {48.0F, 24.0F});
    };

    CHECK(row(0) == ui::rect{{263.0F, 324.0F}, {377.0F, 348.0F}});
    CHECK(row(1) == ui::rect{{246.0F, 324.0F}, {394.0F, 348.0F}});
    CHECK(row(2) == ui::rect{{232.0F, 324.0F}, {408.0F, 348.0F}});
    CHECK(row(4) == ui::rect{{204.0F, 324.0F}, {436.0F, 348.0F}});

    shown.abilities[std::to_underlying(game::ability_slot::class_ability)].held = false;
    CHECK(row(1) == ui::rect{{263.0F, 324.0F}, {377.0F, 348.0F}});
}

TEST_CASE(
    "a mark sits over the creature on the screen, shield under health", "[game][hud]"
) {
    std::ifstream file{std::string{VW_ASSET_DIR} + "/ui/ui.json", std::ios::binary};
    const std::string layout{
        std::istreambuf_iterator<char>{file}, std::istreambuf_iterator<char>{}
    };
    const auto atlas = *ui::atlas::parse(layout);
    ui::canvas canvas;
    canvas.begin(atlas, ui::screen::fit({640.0F, 360.0F}));

    mat4f straight;
    for (int32 at = 0; at < 4; ++at) {
        straight[at, at] = 1.0F;
    }
    const client::hud_view view{
        .view_projection = straight, .eye = {0.0F, 0.0F, 0.0F}, .reach = 10.0F
    };
    const std::array<client::creature_mark, 3> marks{{
        {.anchor       = {0.0F, 0.0F, 0.5F},
         .health_share = 1.0F,
         .guard_share  = 1.0F,
         .has_guard    = true},
        {.anchor = {0.0F, 0.0F, 50.0F}},
        {.anchor = {3.0F, 0.0F, 0.5F}},
    }};
    client::draw_creature_marks(canvas, {.atlas = &atlas}, view, marks);

    const auto quads = canvas.quads();
    REQUIRE_FALSE(quads.empty());
    CHECK(std::ranges::any_of(quads, [](const ui::quad& one) {
        return covers(one, {307.0F, 176.0F}, {333.0F, 179.0F});
    }));
    CHECK(std::ranges::any_of(quads, [](const ui::quad& one) {
        return covers(one, {307.0F, 172.0F}, {333.0F, 175.0F});
    }));
    CHECK(std::ranges::all_of(quads, [](const ui::quad& one) {
        return one.low.x >= 306.0F && one.high.x <= 334.0F;
    }));
}

TEST_CASE(
    "the crosshair stands in the middle of the screen", "[game][hud]"
) {
    std::ifstream file{std::string{VW_ASSET_DIR} + "/ui/ui.json", std::ios::binary};
    const std::string layout{
        std::istreambuf_iterator<char>{file}, std::istreambuf_iterator<char>{}
    };
    const auto atlas = *ui::atlas::parse(layout);
    ui::canvas canvas;
    canvas.begin(atlas, ui::screen::fit({1280.0F, 720.0F}));
    client::draw_crosshair(canvas, {.atlas = &atlas});

    REQUIRE(canvas.quads().size() == 1);
    CHECK(canvas.quads()[0].low == vec2f{633.0F, 353.0F});
    CHECK(canvas.quads()[0].high == vec2f{647.0F, 367.0F});
}

TEST_CASE(
    "a damage number ages, rises and is forgotten when its time is up", "[game][hud]"
) {
    ring stand;
    client::hud_memory memory;
    client::remember_blows(stand.world, stand.fighter, memory, 0.016F);
    CHECK(memory.numbers.empty());

    memory.numbers.push_back({.at = {0.0F, 0.0F, 0.5F}, .amount = 12});
    client::remember_blows(stand.world, stand.fighter, memory, 0.3F);
    REQUIRE(memory.numbers.size() == 1);
    CHECK(memory.numbers[0].age == Catch::Approx(0.3F));

    client::remember_blows(stand.world, stand.fighter, memory, client::damage_number::life_seconds);
    CHECK(memory.numbers.empty());
}

TEST_CASE(
    "damage numbers are drawn as text over the point of the blow", "[game][hud]"
) {
    const std::string hex = "STARTFONT 2.1\nFONT_ASCENT 7\nFONT_DESCENT 1\n";
    std::string glyphs    = hex;
    for (const char symbol : std::string_view{"0123456789-!block"}) {
        glyphs += std::format(
            "STARTCHAR c\nENCODING {}\nDWIDTH 5 0\nBBX 4 7 0 "
            "0\nBITMAP\nF0\n90\n90\n90\n90\n90\nF0\nENDCHAR\n",
            static_cast<int32>(symbol)
        );
    }
    const auto letters = *ui::font::parse_bdf(glyphs);
    ui::glyph_sheet sheet{letters};
    const auto atlas = *ui::atlas::parse(R"({"size": [8, 8], "regions": {}})");

    mat4f straight;
    for (int32 at = 0; at < 4; ++at) {
        straight[at, at] = 1.0F;
    }
    const client::hud_view view{.view_projection = straight};
    const client::hud_skin skin{.atlas = &atlas, .glyphs = &sheet};
    const auto drawn_for = [&](const client::damage_number& one) {
        ui::canvas canvas;
        canvas.begin(atlas, ui::screen::fit({640.0F, 360.0F}));
        const std::array<client::damage_number, 1> numbers{one};
        client::draw_damage_numbers(canvas, skin, view, numbers);
        return std::vector<ui::quad>{canvas.quads().begin(), canvas.quads().end()};
    };

    const auto fresh = drawn_for({.at = {0.0F, 0.0F, 0.5F}, .amount = 12});
    REQUIRE(fresh.size() == 4);
    CHECK(fresh[2].tint.value == color{246, 248, 252, 255}.value);
    CHECK(fresh[2].low.x == Catch::Approx(314.0F));
    CHECK(fresh[2].high.y <= 180.0F);

    const auto late = drawn_for({.at = {0.0F, 0.0F, 0.5F}, .amount = 12, .age = 0.63F});
    REQUIRE(late.size() == 4);
    CHECK(late[2].low.y < fresh[2].low.y - 10.0F);
    CHECK((late[2].tint.value & 0xFFU) < 100U);

    const auto own =
        drawn_for({.at = {0.0F, 0.0F, 0.5F}, .amount = 7, .look = client::damage_look::taken});
    CHECK(own.size() == 4);
    CHECK(own[2].tint.value == color{232, 96, 88, 255}.value);

    const auto strong =
        drawn_for({.at = {0.0F, 0.0F, 0.5F}, .amount = 30, .look = client::damage_look::crit});
    CHECK(strong.size() == 12);

    const auto held = drawn_for({.at = {0.0F, 0.0F, 0.5F}, .look = client::damage_look::blocked});
    CHECK(held.size() == 10);

    CHECK(
        drawn_for({.at = {0.0F, 0.0F, 0.5F}, .amount = 5, .lane = 1})[1].low.x ==
        Catch::Approx(324.0F)
    );
    CHECK(drawn_for({.at = {5.0F, 0.0F, 0.5F}, .amount = 5}).empty());
}

TEST_CASE(
    "the death screen offers to respawn first and to quit second", "[game][hud]"
) {
    std::ifstream file{std::string{VW_ASSET_DIR} + "/ui/ui.json", std::ios::binary};
    const std::string layout{
        std::istreambuf_iterator<char>{file}, std::istreambuf_iterator<char>{}
    };
    const auto atlas = *ui::atlas::parse(layout);
    const client::hud_skin skin{.atlas = &atlas};
    const client::death_words words{.title = "You died", .respawn = "Respawn", .quit = "Quit"};
    constexpr vec2f nowhere{-50.0F, -50.0F};

    ui::menu buttons;
    ui::canvas canvas;
    const auto pass = [&](const ui::menu_input& input) {
        canvas.begin(atlas, ui::screen::fit({640.0F, 360.0F}));
        return client::draw_death_screen(canvas, skin, buttons, input, words);
    };

    canvas.begin(atlas, ui::screen::fit({640.0F, 360.0F}));
    CHECK(
        client::draw_death_screen(
            canvas, skin, buttons, {.pointer = nowhere, .accept = true}, words, 0.5F
        ) == client::menu_choice::none
    );
    REQUIRE(canvas.quads().size() > 1);
    CHECK(std::ranges::all_of(canvas.quads(), [](const ui::quad& one) {
        return (one.tint.value & 0xFFU) == 128U;
    }));

    CHECK(pass({.pointer = nowhere}) == client::menu_choice::none);
    CHECK(canvas.quads()[0].low == vec2f{0.0F, 0.0F});
    CHECK(canvas.quads()[0].high == vec2f{640.0F, 360.0F});

    CHECK(pass({.pointer = nowhere, .accept = true}) == client::menu_choice::respawn);
    CHECK(pass({.pointer = nowhere, .step = 1}) == client::menu_choice::none);
    CHECK(pass({.pointer = nowhere, .accept = true}) == client::menu_choice::quit);

    CHECK(pass({.pointer = {320.0F, 193.0F}, .pointer_held = true}) == client::menu_choice::none);
    CHECK(pass({.pointer = {320.0F, 193.0F}}) == client::menu_choice::respawn);
}

TEST_CASE(
    "the game menu resumes, switches the language or quits", "[game][hud]"
) {
    std::ifstream file{std::string{VW_ASSET_DIR} + "/ui/ui.json", std::ios::binary};
    const std::string layout{
        std::istreambuf_iterator<char>{file}, std::istreambuf_iterator<char>{}
    };
    const auto atlas = *ui::atlas::parse(layout);
    const client::hud_skin skin{.atlas = &atlas};
    const client::menu_words words{
        .title = "Menu", .resume = "Resume", .language = "Language", .quit = "Quit"
    };
    constexpr vec2f nowhere{-50.0F, -50.0F};

    ui::menu buttons;
    ui::canvas canvas;
    const auto pass = [&](const ui::menu_input& input) {
        canvas.begin(atlas, ui::screen::fit({640.0F, 360.0F}));
        return client::draw_game_menu(canvas, skin, buttons, input, words);
    };

    CHECK(pass({.pointer = nowhere, .accept = true}) == client::menu_choice::resume);
    CHECK(pass({.pointer = nowhere, .step = 1, .accept = true}) == client::menu_choice::language);
    CHECK(pass({.pointer = nowhere, .step = 1, .accept = true}) == client::menu_choice::quit);
    CHECK(pass({.pointer = nowhere, .step = 1, .accept = true}) == client::menu_choice::resume);
}

TEST_CASE(
    "the class choice offers one button per class, in the order given", "[game][hud]"
) {
    std::ifstream file{std::string{VW_ASSET_DIR} + "/ui/ui.json", std::ios::binary};
    const std::string layout{
        std::istreambuf_iterator<char>{file}, std::istreambuf_iterator<char>{}
    };
    const auto atlas = *ui::atlas::parse(layout);
    const client::hud_skin skin{.atlas = &atlas};
    const std::array<std::string_view, 3> names{"Warrior", "Archer", "Mage"};
    const client::class_choice_words words{.title = "Choose", .classes = names};
    constexpr vec2f nowhere{-50.0F, -50.0F};

    ui::menu buttons;
    ui::canvas canvas;
    const auto pass = [&](const ui::menu_input& input) {
        canvas.begin(atlas, ui::screen::fit({640.0F, 360.0F}));
        return client::draw_class_choice(canvas, skin, buttons, input, words);
    };

    CHECK_FALSE(pass({.pointer = nowhere}).has_value());
    CHECK(pass({.pointer = nowhere, .accept = true}) == 0);
    CHECK(pass({.pointer = nowhere, .step = 1, .accept = true}) == 1);
    CHECK(pass({.pointer = nowhere, .step = 1, .accept = true}) == 2);
    CHECK(pass({.pointer = nowhere, .step = 1, .accept = true}) == 0);
}

TEST_CASE(
    "the panel reads fury and a stun running on the fighter at once", "[game][hud]"
) {
    ring stand;
    stand.world.system<game::fighter_system>().become(stand.fighter, class_named("warrior"));
    CHECK(std::ranges::none_of(stand.panel().effects, std::identity{}));

    auto& effects = stand.world.system<game::effects_system>();
    effects.start(stand.fighter, game::effect_kind::fury, 8.0F, game::effect_source::ability);
    effects.start(stand.fighter, game::effect_kind::stun, 2.0F, game::effect_source::hit);
    const auto shown = stand.panel();

    CHECK(shown.effects[std::to_underlying(game::effect_kind::fury)]);
    CHECK(shown.effects[std::to_underlying(game::effect_kind::stun)]);
    CHECK_FALSE(shown.effects[std::to_underlying(game::effect_kind::focus)]);
    CHECK_FALSE(shown.effects[std::to_underlying(game::effect_kind::guard_broken)]);
}

TEST_CASE(
    "running effects stand in a row over the resource, holds sharing one stun sign", "[game][hud]"
) {
    client::combat_panel shown;
    shown.max_health   = 1;
    shown.resource     = game::resource_kind::rage;
    shown.resource_max = 100.0F;
    const auto stuns   = [](const std::vector<ui::quad>& quads) {
        return std::ranges::count_if(quads, [](const ui::quad& one) {
            return one.uv_low == vec2f{80.0F / 128.0F, 16.0F / 128.0F};
        });
    };

    const auto calm = drawn(shown);
    CHECK(stuns(calm) == 0);
    CHECK(spread_of(calm, {96.0F, 32.0F}, {112.0F, 48.0F}).low.x == 1.0e9F);

    shown.effects[std::to_underlying(game::effect_kind::fury)]         = true;
    shown.effects[std::to_underlying(game::effect_kind::stun)]         = true;
    shown.effects[std::to_underlying(game::effect_kind::guard_broken)] = true;
    const auto quads                                                   = drawn(shown);

    CHECK(
        spread_of(quads, {96.0F, 32.0F}, {112.0F, 48.0F}) ==
        ui::rect{{383.0F, 284.0F}, {399.0F, 300.0F}}
    );
    CHECK(
        spread_of(quads, {80.0F, 16.0F}, {93.0F, 25.0F}) ==
        ui::rect{{368.0F, 291.0F}, {381.0F, 300.0F}}
    );
    CHECK(stuns(quads) == 1);
}

TEST_CASE(
    "without a resource the effects row clears the guard strip over health", "[game][hud]"
) {
    client::combat_panel shown;
    shown.max_health                                              = 1;
    shown.effects[std::to_underlying(game::effect_kind::parried)] = true;

    const auto quads = drawn(shown);
    CHECK(
        spread_of(quads, {80.0F, 16.0F}, {93.0F, 25.0F}) ==
        ui::rect{{344.0F, 284.0F}, {357.0F, 293.0F}}
    );
}

TEST_CASE(
    "the panel keys are the bound inputs, named by the lines or in capitals", "[game][hud]"
) {
    const auto words =
        *ui::text_table::parse(R"({"key.mouse_4": "M4", "key.left_shift": "Shift"})");

    const auto plain = client::label_hud_keys(client::default_input_bindings(), words);
    CHECK(plain.abilities == std::array<std::string, game::ability_slot_count>{"Q", "E", "R", "Z"});
    CHECK(
        plain.pockets ==
        std::array<std::string, game::outfit_component::pocket_count>{"1", "2", "3", "4"}
    );
    CHECK(plain.interact == "F");

    client::input_bindings moved = client::default_input_bindings();
    std::erase_if(moved.key_actions, [](const client::key_action_binding& one) {
        return one.action == client::input_action::ability_1 ||
            one.action == client::input_action::ability_class ||
            one.action == client::input_action::interact;
    });
    moved.button_actions.push_back({mouse::buttons::BUTTON_4, client::input_action::ability_1});
    moved.key_actions.push_back({keyboard::keys::LEFT_SHIFT, client::input_action::interact});
    moved.key_actions.push_back({keyboard::keys::F5, client::input_action::interact});

    const auto relabelled = client::label_hud_keys(moved, words);
    CHECK(relabelled.abilities[0] == "M4");
    CHECK(relabelled.abilities[3].empty());
    CHECK(relabelled.interact == "Shift");
    CHECK(client::bound_input(moved, game::command_action::ability_class).empty());
    CHECK(client::bound_input(moved, game::command_action::attack) == "mouse_left");
}

namespace {

class counted_screen final : public client::screen {
public:
    counted_screen(
        std::string_view named, uint32& closings
    )
        : named_{named}, closings_{&closings} {}

    [[nodiscard]] auto show(
        client::screen_context&
    ) -> bool override {
        return true;
    }

    auto closed(
        ecs::world&
    ) -> void override {
        ++*closings_;
    }

    [[nodiscard]] auto name() const -> std::string_view override {
        return named_;
    }

private:
    std::string_view named_;
    uint32* closings_;
};

}  // namespace

TEST_CASE(
    "the screen stack shows its top and closes each screen it lets go of", "[game][hud][screens]"
) {
    ecs::world world;
    client::screen_stack screens;
    uint32 closings = 0;
    REQUIRE_FALSE(screens.is_open());
    REQUIRE(screens.top() == nullptr);

    screens.push(std::make_unique<counted_screen>("menu", closings));
    screens.push(std::make_unique<counted_screen>("inventory", closings));
    CHECK(screens.is_open());
    CHECK(screens.shows("inventory"));
    CHECK_FALSE(screens.shows("menu"));

    screens.pop(world);
    CHECK(closings == 1);
    CHECK(screens.shows("menu"));

    screens.push(std::make_unique<counted_screen>("death", closings));
    screens.clear(world);
    CHECK(closings == 3);
    CHECK_FALSE(screens.is_open());
    screens.pop(world);
    CHECK(closings == 3);
}
