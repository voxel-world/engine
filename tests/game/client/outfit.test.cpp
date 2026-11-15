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

struct wardrobe {
    job_system jobs;
    ecs::world world;
    vw::content::vox_parser_plain parser;
    vw::content::model_library library{
        world.resource<vw::content::model_registry>(), world.voxel_types(), VW_ASSET_DIR
    };
    vw::content::asset_storage assets{parser, library};
    ecs::entity fighter;

    wardrobe() {
        auto items = game::item_catalog::load(std::string{VW_ASSET_DIR} + "/data/items.json");
        REQUIRE(items.has_value());
        for (const std::string_view name :
             {"p_humanoid", "p_sword", "p_shield", "p_bow", "p_arrow"}) {
            assets.load_prefab(
                std::string{name}, vw::content::asset_ref{std::format("prefabs/{}.vox", name)}
            );
        }
        for (const game::item_template& kind : items->kinds()) {
            for (const std::string& piece : kind.looks.prefabs) {
                assets.load_prefab(
                    piece, vw::content::asset_ref{std::format("prefabs/{}.vox", piece)}
                );
            }
        }
        gfx::install_presentation(world);
        client::install_systems(world, assets, std::move(*items), {}, {}, classes_of_game());
        fighter = world.system<game::fighter_system>().spawn();
        outfit().grant(fighter);
    }

    [[nodiscard]] auto outfit() -> game::outfit_system& {
        return world.system<game::outfit_system>();
    }

    [[nodiscard]] auto items() -> const game::item_catalog& {
        return world.resource<game::item_catalog>();
    }

    [[nodiscard]] auto stats() -> const game::combat_stats_component& {
        return world.get<game::combat_stats_component>(fighter);
    }

    [[nodiscard]] auto view() const -> game::fighter_view {
        return game::fighter_view{world, fighter};
    }

    [[nodiscard]] auto worn() -> const game::outfit_component& {
        return world.get<game::outfit_component>(fighter);
    }

    auto put_on(
        std::string_view id
    ) -> game::outfit_system::outcome {
        REQUIRE(outfit().give(fighter, items().plain(*items().find(id))));
        const auto bag = world.get<game::inventory_component>(fighter).get_bag();
        for (std::size_t index = bag.size(); index > 0; --index) {
            if (bag[index - 1] && items().kind(bag[index - 1]->kind).id == id) {
                return outfit().wear(fighter, index - 1);
            }
        }
        return std::unexpected{game::wear_refusal::nothing_there};
    }

    [[nodiscard]] auto in_bag() -> std::size_t {
        const auto& bag = world.get<game::inventory_component>(fighter);
        return bag.get_bag().size() - bag.free_slots();
    }
};

}  // namespace

TEST_CASE(
    "a bare body has the health of its own vitality and no armour", "[game][outfit]"
) {
    wardrobe stand;
    CHECK(stand.view().vigor().max_health == 60);
    CHECK(stand.view().vigor().health == 60);
    CHECK(stand.stats().armor == 0.0F);
    CHECK(stand.stats().weapon_damage == 0.0F);
    CHECK(stand.stats().crit_chance == Catch::Approx(0.05F));
    CHECK(stand.worn().pace == 1.0F);
    CHECK(stand.view().kit().loadout == game::loadout::unarmed);
}

TEST_CASE(
    "a class starts with its kit worn", "[game][outfit]"
) {
    wardrobe stand;
    stand.world.system<game::fighter_system>().become(stand.fighter, class_named("warrior"));

    CHECK(stand.view().kit().loadout == game::loadout::melee);
    CHECK(stand.view().hands().has_weapon());
    CHECK(stand.view().hands().has_shield());
    CHECK(stand.stats().weapon_damage == 10.0F);
    CHECK(stand.view().guard().max_durability == 120.0F);
    CHECK(stand.view().vigor().max_health == 60);
    CHECK(stand.worn().load == 7.0F);
    CHECK(stand.in_bag() == 0);

    stand.world.system<game::fighter_system>().become(stand.fighter, class_named("archer"));
    CHECK(stand.view().kit().loadout == game::loadout::bow);
    CHECK(stand.view().hands().has_bow());
    CHECK_FALSE(stand.view().hands().has_shield());
    CHECK(stand.in_bag() == 3);
    const uint32 arrows = *stand.items().arrow_kind();
    CHECK(stand.outfit().count_of(stand.fighter, arrows) == 20);

    REQUIRE(stand.outfit().spend(stand.fighter, arrows, 15));
    stand.world.system<game::fighter_system>().become(stand.fighter, class_named("archer"));
    CHECK(stand.outfit().count_of(stand.fighter, arrows) == 20);
}

TEST_CASE(
    "dressing for a class replaces everything carried with the lowest tier of that class",
    "[game][outfit]"
) {
    for (const auto cls : {class_named("warrior"), class_named("archer")}) {
        wardrobe stand;
        stand.world.system<game::fighter_system>().become(stand.fighter, cls);
        REQUIRE(
            stand.outfit().give(stand.fighter, stand.items().plain(*stand.items().find("gold"))) ==
            1
        );
        REQUIRE(
            stand.outfit().give(
                stand.fighter, stand.items().plain(*stand.items().find("backpack_3"))
            ) == 1
        );
        const auto foreign =
            cls == class_named("warrior") ? "helmet_medium_hood_1" : "helmet_heavy_templar_1";
        REQUIRE(
            stand.outfit().give(stand.fighter, stand.items().plain(*stand.items().find(foreign))) ==
            1
        );

        stand.outfit().dress_as(stand.fighter, cls);
        INFO("class " << std::to_underlying(cls));

        const auto& gear = classes_of_game().get(cls).gear;
        for (std::size_t slot = 0; slot < game::item_slot_count; ++slot) {
            const auto& one = stand.worn().get_worn(static_cast<game::item_slot>(slot));
            if (static_cast<game::item_slot>(slot) == game::item_slot::offhand &&
                cls == class_named("archer")) {
                CHECK_FALSE(one.has_value());
                continue;
            }
            REQUIRE(one.has_value());
            const auto& kind = stand.items().kind(one->kind);
            CHECK(gear.allows(kind));
            CHECK(kind.stats.tier == 1);
        }
        CHECK(
            stand.items().kind(stand.worn().get_worn(game::item_slot::back)->kind).id ==
            "backpack_1"
        );

        const auto bag = stand.world.get<game::inventory_component>(stand.fighter).get_bag();
        CHECK(bag.size() == 12);
        const uint32 arrows = *stand.items().arrow_kind();
        CHECK(stand.in_bag() == (cls == class_named("archer") ? 1U : 0U));
        CHECK(
            stand.outfit().count_of(stand.fighter, arrows) ==
            (cls == class_named("archer") ? 20U : 0U)
        );

        const auto& pocket = stand.worn().get_pocket(0);
        REQUIRE(pocket.has_value());
        CHECK(stand.items().kind(pocket->kind).id == "potion_1");
        CHECK(pocket->count == stand.items().kind(pocket->kind).stack.pocket);
        CHECK(stand.stats().armor > 0.0F);
        CHECK(stand.view().vigor().max_health > 60);
    }
}

TEST_CASE(
    "arrows are spent from the smallest stack first", "[game][outfit]"
) {
    wardrobe stand;
    const uint32 arrows = *stand.items().arrow_kind();
    game::item few      = stand.items().plain(arrows);
    few.count           = 3;
    game::item full     = stand.items().plain(arrows);
    full.count          = 20;
    REQUIRE(stand.outfit().give(stand.fighter, full, 0) == 20);
    REQUIRE(stand.outfit().give(stand.fighter, few, 1) == 3);
    CHECK(stand.outfit().count_of(stand.fighter, arrows) == 23);

    REQUIRE(stand.outfit().spend(stand.fighter, arrows, 4));
    const auto bag = stand.world.get<game::inventory_component>(stand.fighter).get_bag();
    CHECK_FALSE(bag[1].has_value());
    REQUIRE(bag[0].has_value());
    CHECK(bag[0]->count == 19);

    CHECK_FALSE(stand.outfit().spend(stand.fighter, arrows, 20));
    CHECK(stand.outfit().count_of(stand.fighter, arrows) == 19);
}

TEST_CASE(
    "armour put on adds its numbers and taken off gives them back", "[game][outfit]"
) {
    wardrobe stand;
    stand.world.system<game::fighter_system>().become(stand.fighter, class_named("warrior"));

    REQUIRE(stand.put_on("helmet_heavy_templar_1").has_value());
    CHECK(stand.stats().armor == 5.0F);
    CHECK(stand.view().vigor().max_health == 70);
    CHECK(stand.view().vigor().health == 70);
    CHECK(stand.in_bag() == 0);

    REQUIRE(stand.put_on("chestplate_heavy_templar_1").has_value());
    REQUIRE(stand.put_on("gloves_heavy_1").has_value());
    REQUIRE(stand.put_on("boots_heavy_1").has_value());
    CHECK(stand.stats().armor == 28.0F);
    CHECK(stand.view().vigor().max_health == 100);
    CHECK(stand.worn().load == 25.0F);
    CHECK(stand.worn().pace == Catch::Approx(0.9F));

    REQUIRE(stand.outfit().take_off(stand.fighter, game::item_slot::body).has_value());
    CHECK(stand.stats().armor == 13.0F);
    CHECK(stand.view().vigor().max_health == 90);
    CHECK(stand.view().vigor().health == 90);
    CHECK(stand.in_bag() == 1);
    CHECK(stand.worn().load == 25.0F);
}

TEST_CASE(
    "any class wears armour of any line, but only its own weapons", "[game][outfit]"
) {
    wardrobe stand;
    stand.world.system<game::fighter_system>().become(stand.fighter, class_named("archer"));

    CHECK(stand.put_on("helmet_heavy_templar_1").has_value());
    CHECK(stand.stats().armor == 5.0F);
    CHECK(stand.put_on("chestplate_medium_hood_1").has_value());
    CHECK(stand.stats().armor == 12.0F);

    const auto blade = stand.put_on("sword_1");
    REQUIRE_FALSE(blade.has_value());
    CHECK(blade.error() == game::wear_refusal::not_for_class);
}

TEST_CASE(
    "only the units of the class's own attribute add to damage", "[game][outfit]"
) {
    wardrobe stand;
    auto& fighters = stand.world.system<game::fighter_system>();
    fighters.become(stand.fighter, class_named("warrior"));

    auto strong           = stand.items().plain(*stand.items().find("helmet_heavy_templar_1"));
    strong.rarity         = game::item_rarity::uncommon;
    strong.attribute      = game::attribute_kind::strength;
    strong.main_attribute = 2;
    auto agile            = stand.items().plain(*stand.items().find("gloves_medium_1"));
    agile.rarity          = game::item_rarity::uncommon;
    agile.attribute       = game::attribute_kind::agility;
    agile.main_attribute  = 3;
    agile.vitality_bonus  = 1;
    for (const game::item& one : {strong, agile}) {
        REQUIRE(stand.outfit().give(stand.fighter, one));
        const auto bag = stand.world.get<game::inventory_component>(stand.fighter).get_bag();
        const auto at  = std::ranges::find(bag, std::optional<game::item>{one});
        REQUIRE(at != bag.end());
        const auto index = static_cast<std::size_t>(at - bag.begin());
        REQUIRE(stand.outfit().wear(stand.fighter, index).has_value());
    }
    CHECK(stand.stats().main_attribute == 2.0F);
    CHECK(stand.worn().vitality == 7.0F);

    fighters.become(stand.fighter, class_named("archer"));
    CHECK(stand.stats().main_attribute == 3.0F);
    CHECK(stand.worn().vitality == 7.0F);
}

TEST_CASE(
    "each class carries as much as its own capacity", "[game][outfit]"
) {
    wardrobe stand;
    auto& fighters = stand.world.system<game::fighter_system>();
    stand.outfit().refresh(stand.fighter);
    CHECK(stand.worn().capacity == 40.0F);
    fighters.become(stand.fighter, class_named("warrior"));
    CHECK(stand.worn().capacity == 45.0F);
    fighters.become(stand.fighter, class_named("archer"));
    CHECK(stand.worn().capacity == 40.0F);
}

TEST_CASE(
    "a two-handed weapon sends the shield to the bag", "[game][outfit]"
) {
    wardrobe stand;
    REQUIRE(stand.put_on("sword_1").has_value());
    REQUIRE(stand.put_on("shield_1").has_value());
    CHECK(stand.view().hands().has_shield());
    CHECK(stand.in_bag() == 0);

    REQUIRE(stand.put_on("bow_1").has_value());
    CHECK(stand.view().hands().has_bow());
    CHECK_FALSE(stand.view().hands().has_shield());
    CHECK(stand.in_bag() == 2);
    CHECK_FALSE(stand.worn().get_worn(game::item_slot::offhand).has_value());

    REQUIRE(stand.put_on("shield_1").has_value());
    CHECK(stand.view().hands().has_shield());
    CHECK_FALSE(stand.view().hands().has_bow());
    CHECK_FALSE(stand.worn().get_worn(game::item_slot::weapon).has_value());
}

TEST_CASE(
    "everything carried weighs, and too much of it takes the dodge away", "[game][outfit]"
) {
    wardrobe stand;
    stand.world.system<game::dodge_system>().grant(stand.fighter);
    stand.world.system<game::stamina_system>().grant(stand.fighter);
    const auto chest = stand.items().plain(*stand.items().find("chestplate_heavy_templar_1"));

    REQUIRE(stand.outfit().give(stand.fighter, chest));
    REQUIRE(stand.outfit().give(stand.fighter, chest));
    CHECK(stand.worn().load == 20.0F);
    CHECK(stand.worn().pace == 1.0F);
    CHECK_FALSE(stand.view().stamina().barred);

    REQUIRE(stand.outfit().give(stand.fighter, chest));
    CHECK(stand.worn().pace == Catch::Approx(0.9F));
    CHECK_FALSE(stand.view().stamina().barred);

    REQUIRE(stand.outfit().give(stand.fighter, chest));
    REQUIRE(stand.outfit().give(stand.fighter, chest));
    CHECK(stand.worn().load == 50.0F);
    CHECK(stand.worn().pace == Catch::Approx(0.6F));
    CHECK(stand.view().stamina().barred);

    CHECK(
        stand.world.get<ecs::rigid_body_component>(stand.fighter).mass ==
        Catch::Approx(game::fighter_recipe{}.mass + 50.0F)
    );

    CHECK(stand.outfit().discard(stand.fighter, 0).has_value());
    CHECK(stand.worn().load == 40.0F);
    CHECK(
        stand.world.get<ecs::rigid_body_component>(stand.fighter).mass ==
        Catch::Approx(game::fighter_recipe{}.mass + 40.0F)
    );
    CHECK_FALSE(stand.view().stamina().barred);
}

TEST_CASE(
    "a fighter without an outfit keeps the numbers of its recipe and class", "[game][outfit]"
) {
    wardrobe stand;
    auto& fighters   = stand.world.system<game::fighter_system>();
    const auto other = fighters.spawn();
    fighters.become(other, class_named("warrior"));
    const game::fighter_view its{stand.world, other};
    CHECK(its.vigor().max_health == 100);
    CHECK(stand.world.get<game::combat_stats_component>(other).armor == 28.0F);
    CHECK(its.hands().has_shield());
}

TEST_CASE(
    "the gear screen wears from the bag and takes off from the body", "[game][outfit][hud]"
) {
    wardrobe stand;
    stand.world.system<game::fighter_system>().become(stand.fighter, class_named("warrior"));
    REQUIRE(stand.outfit().give(
        stand.fighter, stand.items().plain(*stand.items().find("helmet_heavy_templar_1"))
    ));

    const client::inventory_view shown = client::read_inventory(stand.world, stand.fighter);
    REQUIRE(shown.is_open);
    REQUIRE(shown.worn[std::to_underlying(game::item_slot::weapon)].kind != nullptr);
    CHECK(shown.worn[std::to_underlying(game::item_slot::weapon)].kind->id == "sword_1");
    CHECK(shown.worn[std::to_underlying(game::item_slot::head)].kind == nullptr);
    REQUIRE(shown.bag[0].kind != nullptr);
    CHECK(shown.bag[0].kind->id == "helmet_heavy_templar_1");
    CHECK(shown.max_health == 60);
    CHECK(shown.attribute == game::attribute_kind::strength);

    std::ifstream file{std::string{VW_ASSET_DIR} + "/ui/ui.json", std::ios::binary};
    const std::string layout{
        std::istreambuf_iterator<char>{file}, std::istreambuf_iterator<char>{}
    };
    const auto atlas = *ui::atlas::parse(layout);
    const client::hud_skin skin{.atlas = &atlas};
    constexpr vec2f nowhere{-50.0F, -50.0F};
    ui::menu slots;
    ui::canvas canvas;
    const auto pass = [&](const ui::menu_input& input) {
        canvas.begin(atlas, ui::screen::fit({640.0F, 360.0F}));
        return client::draw_inventory(canvas, skin, slots, input, shown);
    };

    CHECK(
        pass({.pointer = nowhere, .accept = true}).what ==
        game::inventory_choice::kind::toggle_stats
    );
    CHECK_FALSE(canvas.quads().empty());

    CHECK(
        pass({.pointer = nowhere, .step = 1, .accept = true}).what ==
        game::inventory_choice::kind::none
    );
    const auto off = pass({.pointer = nowhere, .step = 5, .accept = true});
    CHECK(off.what == game::inventory_choice::kind::take_off);
    CHECK(off.slot == game::item_slot::weapon);

    CHECK(
        pass({.pointer = nowhere, .step = 2, .accept = true}).what ==
        game::inventory_choice::kind::none
    );

    const auto on = pass({.pointer = nowhere, .step = 1, .accept = true});
    CHECK(on.what == game::inventory_choice::kind::wear);
    CHECK(on.bag_index == 0);

    const auto closed = canvas.quads().size();
    canvas.begin(atlas, ui::screen::fit({640.0F, 360.0F}));
    static_cast<void>(client::draw_inventory(
        canvas, skin, slots, {.pointer = nowhere}, shown, {.stats_open = true}
    ));
    CHECK(canvas.quads().size() > closed);

    CHECK(
        pass({.pointer = nowhere, .step = 1, .accept = true}).what ==
        game::inventory_choice::kind::none
    );

    canvas.begin(atlas, ui::screen::fit({640.0F, 360.0F}));
    const auto scrolled = client::draw_inventory(
        canvas,
        skin,
        slots,
        {.pointer = {100.0F, 150.0F}, .wheel = -3.0F},
        shown,
        {.stats_open = true, .stats_first = 5}
    );
    CHECK(scrolled.stats_first == 0);

    for (const std::string_view hint :
         {"slot_head",
          "slot_body",
          "slot_hands",
          "slot_feet",
          "slot_weapon",
          "slot_offhand",
          "slot_back",
          "slot_pocket"}) {
        INFO(hint);
        CHECK(atlas.find(hint) != nullptr);
    }
}

TEST_CASE(
    "the gear screen is written out as quads for a look without the game", "[.snapshot]"
) {
    const char* folder = std::getenv("VW_SNAPSHOT_DIR");
    REQUIRE(folder != nullptr);

    wardrobe stand;
    stand.world.system<game::fighter_system>().become(stand.fighter, class_named("warrior"));
    game::dice dice{4, game::dice_stream::loot};
    for (const std::string_view id :
         {"helmet_heavy_templar_1", "chestplate_heavy_templar_1", "boots_heavy_1"}) {
        REQUIRE(stand.put_on(id).has_value());
    }
    for (const std::string_view id :
         {"gloves_heavy_1", "sword_1", "helmet_medium_hood_1", "bow_1", "boots_medium_1"}) {
        REQUIRE(stand.outfit().give(
            stand.fighter,
            stand.items().roll(*stand.items().find(id), game::item_rarity::uncommon, dice)
        ));
    }

    const auto whole = [](const std::string& path) {
        std::ifstream file{path, std::ios::binary};
        return std::string{std::istreambuf_iterator<char>{file}, std::istreambuf_iterator<char>{}};
    };
    const std::string assets{VW_ASSET_DIR};
    const auto atlas   = *ui::atlas::parse(whole(assets + "/ui/ui.json"));
    const auto letters = *ui::font::parse_bdf(whole(assets + "/ui/fonts/fusion-pixel-10.bdf"));
    const auto words   = *ui::text_table::parse(whole(assets + "/lang/ru.json"));
    ui::glyph_sheet sheet{letters};
    const client::hud_skin skin{.atlas = &atlas, .glyphs = &sheet, .words = &words};

    const vec2f extent{1280.0F, 720.0F};
    ui::menu slots;
    ui::canvas canvas;
    const ui::menu_input input{.pointer = {742.0F, 318.0F}, .pointer_moved = true};
    const auto shown = client::read_inventory(stand.world, stand.fighter);
    for (int32 frame = 0; frame < 2; ++frame) {
        canvas.begin(atlas, ui::screen::fit(extent));
        client::draw_combat_panel(
            canvas, skin, client::read_combat_panel(stand.world, stand.fighter)
        );
        static_cast<void>(
            client::draw_inventory(canvas, skin, slots, input, shown, {.stats_open = true})
        );
    }

    std::ofstream quads{std::string{folder} + "/quads.txt"};
    quads << extent.x << ' ' << extent.y << '\n';
    for (const ui::quad& one : canvas.quads()) {
        quads << (one.sheet == ui::sheet_kind::glyphs ? 1 : 0) << ' ' << one.low.x << ' '
              << one.low.y << ' ' << one.high.x << ' ' << one.high.y << ' ' << one.uv_low.x << ' '
              << one.uv_low.y << ' ' << one.uv_high.x << ' ' << one.uv_high.y << ' '
              << one.tint.value << '\n';
    }
    std::ofstream glyphs{std::string{folder} + "/glyphs.bin", std::ios::binary};
    glyphs.write(
        reinterpret_cast<const char*>(sheet.pixels().data()),
        static_cast<std::streamsize>(sheet.pixels().size())
    );
}

TEST_CASE(
    "the doll is the fighter's own body with what it wears, upright whichever way it faces",
    "[game][outfit][hud]"
) {
    wardrobe stand;
    stand.world.system<game::fighter_system>().become(stand.fighter, class_named("warrior"));
    stand.world.step();
    const auto bare = client::read_doll(stand.world, stand.fighter);
    REQUIRE_FALSE(bare.is_empty());

    REQUIRE(stand.put_on("helmet_heavy_templar_1"));
    stand.world.step();
    const auto dressed = client::read_doll(stand.world, stand.fighter);
    CHECK(dressed.parts.size() == bare.parts.size() + 1);

    stand.world.edit<ecs::transform_component>(stand.fighter).set_position({40.0F, 7.0F, -12.0F});
    stand.world.edit<ecs::transform_component>(stand.fighter)
        .set_rotation_euler({0.0F, 1.2F, 0.0F});
    stand.world.step();
    const auto moved = client::read_doll(stand.world, stand.fighter);
    CHECK(moved.centre.x == Catch::Approx(dressed.centre.x).margin(1.0F));
    CHECK(moved.centre.y == Catch::Approx(dressed.centre.y).margin(1.0F));
    CHECK(moved.centre.z == Catch::Approx(dressed.centre.z).margin(1.0F));
    CHECK(moved.radius == Catch::Approx(dressed.radius).margin(1.0F));

    CHECK(client::read_doll(stand.world, ecs::invalid_entity).is_empty());
}

TEST_CASE(
    "what stacks tops up a stack before it takes a new slot", "[game][outfit]"
) {
    wardrobe stand;
    const uint32 cloth_kind = *stand.items().find("cloth");
    game::item cloth        = stand.items().plain(cloth_kind);
    const auto bag          = [&] {
        return stand.world.get<game::inventory_component>(stand.fighter).get_bag();
    };
    const std::size_t held = stand.in_bag();

    cloth.count = 6;
    CHECK(stand.outfit().give(stand.fighter, cloth) == 6);
    CHECK(stand.in_bag() == held + 1);

    cloth.count = 7;
    CHECK(stand.outfit().give(stand.fighter, cloth) == 7);
    CHECK(stand.in_bag() == held + 2);
    std::vector<uint32> stacks;
    for (const auto& one : bag()) {
        if (one && one->kind == cloth_kind) {
            stacks.push_back(one->count);
        }
    }
    CHECK(stacks == std::vector<uint32>{10, 3});
    CHECK(stand.worn().load == Catch::Approx(13.0F * stand.items().kind(cloth_kind).stats.weight));

    const game::item sword = stand.items().plain(*stand.items().find("sword_1"));
    CHECK(stand.outfit().give(stand.fighter, sword) == 1);
    CHECK(stand.outfit().give(stand.fighter, sword) == 1);
    CHECK(stand.in_bag() == held + 4);
}

TEST_CASE(
    "a full bag takes what still fits into its stacks and leaves the rest", "[game][outfit]"
) {
    wardrobe stand;
    const game::item sword = stand.items().plain(*stand.items().find("sword_1"));
    game::item gold        = stand.items().plain(*stand.items().find("gold"));
    gold.count             = 45;
    REQUIRE(stand.outfit().give(stand.fighter, gold) == 45);
    while (stand.outfit().give(stand.fighter, sword) == 1) {}
    REQUIRE(stand.world.get<game::inventory_component>(stand.fighter).free_slots() == 0);

    gold.count = 20;
    CHECK(stand.outfit().give(stand.fighter, gold) == 5);
    CHECK(stand.outfit().give(stand.fighter, gold) == 0);
    CHECK(stand.outfit().give(stand.fighter, sword) == 0);
}

TEST_CASE(
    "what is not worn cannot be put on", "[game][outfit]"
) {
    wardrobe stand;
    const auto worn = stand.put_on("potion_1");
    REQUIRE_FALSE(worn.has_value());
    CHECK(worn.error() == game::wear_refusal::not_worn);
}

TEST_CASE(
    "a backpack adds bag slots and comes off only when the rest fits without it", "[game][outfit]"
) {
    wardrobe stand;
    const auto slots = [&] {
        return stand.world.get<game::inventory_component>(stand.fighter).get_bag().size();
    };
    const auto free = [&] {
        return stand.world.get<game::inventory_component>(stand.fighter).free_slots();
    };
    const game::item sword = stand.items().plain(*stand.items().find("sword_1"));
    REQUIRE(slots() == 8);
    const std::size_t held = stand.in_bag();

    REQUIRE(stand.put_on("backpack_3").has_value());
    CHECK(slots() == 16);
    CHECK(stand.in_bag() == held);
    CHECK(stand.worn().get_worn(game::item_slot::back).has_value());

    while (free() > 0) {
        REQUIRE(stand.outfit().give(stand.fighter, sword) == 1);
    }
    const auto full = stand.outfit().take_off(stand.fighter, game::item_slot::back);
    REQUIRE_FALSE(full.has_value());
    CHECK(full.error() == game::wear_refusal::no_room);
    CHECK(slots() == 16);

    for (std::size_t index = 0; index < 9; ++index) {
        REQUIRE(stand.outfit().discard(stand.fighter, index).has_value());
    }
    REQUIRE(stand.in_bag() == 7);
    REQUIRE(stand.outfit().take_off(stand.fighter, game::item_slot::back).has_value());
    CHECK(slots() == 8);
    CHECK(free() == 0);
    CHECK_FALSE(stand.worn().get_worn(game::item_slot::back).has_value());

    const auto shown = client::read_inventory(stand.world, stand.fighter);
    CHECK(shown.bag_open == 8);
}

TEST_CASE(
    "every class wears a backpack, and it is rolled plain", "[game][outfit]"
) {
    wardrobe stand;
    const game::item_template& pack = stand.items().kind(*stand.items().find("backpack_1"));
    CHECK(pack.wear.capacity == 4);
    CHECK(classes_of_game().get(game::class_kind::none).gear.allows(pack));
    for (const game::class_def& one : classes_of_game().defs()) {
        CHECK(one.gear.allows(pack));
    }
    game::dice dice{3, game::dice_stream::loot};
    CHECK(
        stand.items()
            .roll(*stand.items().find("backpack_1"), game::item_rarity::rare, dice)
            .rarity == game::item_rarity::common
    );
    CHECK(std::filesystem::exists(std::string{VW_ASSET_DIR} + "/prefabs/p_backpack_1.vox"));
}

TEST_CASE(
    "a stack let onto the same stack fills it and anything else swaps places", "[game][outfit]"
) {
    wardrobe stand;
    auto cloth  = stand.items().plain(*stand.items().find("cloth"));
    cloth.count = 6;
    REQUIRE(stand.outfit().give(stand.fighter, cloth, 0) == 6);
    cloth.count = 7;
    REQUIRE(stand.outfit().give(stand.fighter, cloth, 3) == 7);
    const auto bag = [&] {
        return stand.world.get<game::inventory_component>(stand.fighter).get_bag();
    };
    REQUIRE(bag()[3].has_value());
    CHECK(bag()[3]->count == 7);

    REQUIRE(stand.outfit().shift(stand.fighter, 3, 0));
    CHECK(bag()[0]->count == 10);
    CHECK(bag()[3]->count == 3);

    REQUIRE(stand.outfit().give(
        stand.fighter, stand.items().plain(*stand.items().find("helmet_heavy_templar_1")), 5
    ));
    REQUIRE(stand.outfit().shift(stand.fighter, 5, 3));
    CHECK(stand.items().kind(bag()[3]->kind).id == "helmet_heavy_templar_1");
    CHECK(stand.items().kind(bag()[5]->kind).id == "cloth");
    CHECK_FALSE(stand.outfit().shift(stand.fighter, 6, 1));
}

TEST_CASE(
    "a worn thing comes off into the chosen cell, or swaps with one for its slot", "[game][outfit]"
) {
    wardrobe stand;
    stand.world.system<game::fighter_system>().become(stand.fighter, class_named("warrior"));
    REQUIRE(stand.put_on("helmet_heavy_templar_1").has_value());
    REQUIRE(stand.outfit().take_off(stand.fighter, game::item_slot::head, 5).has_value());
    const auto bag = [&] {
        return stand.world.get<game::inventory_component>(stand.fighter).get_bag();
    };
    REQUIRE(bag()[5].has_value());
    CHECK_FALSE(stand.worn().get_worn(game::item_slot::head).has_value());

    REQUIRE(stand.outfit().wear(stand.fighter, 5).has_value());
    auto other   = stand.items().plain(*stand.items().find("helmet_heavy_templar_1"));
    other.rarity = game::item_rarity::uncommon;
    REQUIRE(stand.outfit().give(stand.fighter, other, 2));
    REQUIRE(stand.outfit().take_off(stand.fighter, game::item_slot::head, 2).has_value());
    CHECK(stand.worn().get_worn(game::item_slot::head)->rarity == game::item_rarity::uncommon);
    CHECK(bag()[2]->rarity == game::item_rarity::common);
}

TEST_CASE(
    "a worn thing can be thrown off unless the bag would not hold what it carries", "[game][outfit]"
) {
    wardrobe stand;
    stand.world.system<game::fighter_system>().become(stand.fighter, class_named("warrior"));
    REQUIRE(stand.put_on("helmet_heavy_templar_1").has_value());
    const auto gone = stand.outfit().discard(stand.fighter, game::item_slot::head);
    REQUIRE(gone.has_value());
    CHECK(stand.items().kind(gone->kind).id == "helmet_heavy_templar_1");
    CHECK_FALSE(stand.worn().get_worn(game::item_slot::head).has_value());
    CHECK(stand.stats().armor == 0.0F);
    CHECK(
        stand.outfit().discard(stand.fighter, game::item_slot::head).error() ==
        game::wear_refusal::nothing_there
    );

    REQUIRE(stand.put_on("backpack_1").has_value());
    const auto open = stand.world.get<game::inventory_component>(stand.fighter).get_bag().size();
    for (std::size_t index = 0; index < open; ++index) {
        REQUIRE(stand.outfit().give(
            stand.fighter, stand.items().plain(*stand.items().find("helmet_heavy_templar_1"))
        ));
    }
    CHECK(
        stand.outfit().discard(stand.fighter, game::item_slot::back).error() ==
        game::wear_refusal::no_room
    );
    CHECK(stand.worn().get_worn(game::item_slot::back).has_value());
}

namespace {

auto potions(
    wardrobe& stand, uint32 count
) -> game::item {
    game::item made = stand.items().plain(*stand.items().find("potion_1"));
    made.count      = count;
    return made;
}

auto wound(
    wardrobe& stand
) -> int32 {
    game::fighter_recipe foe;
    foe.side          = game::faction::undead;
    const auto other  = stand.world.system<game::fighter_system>().spawn(foe);
    const auto struck = stand.world.system<game::combat_system>().land({
        .attacker          = other,
        .target            = stand.fighter,
        .action_multiplier = 3.0F,
        .unarmed           = true,
    });
    REQUIRE(struck.damage > 0);
    return stand.world.get<game::health_component>(stand.fighter).health;
}

}  // namespace

TEST_CASE(
    "a pocket holds only what can be used, no more than its own stack, and only while open",
    "[game][outfit][pockets]"
) {
    wardrobe stand;
    REQUIRE(stand.worn().open_pockets == 1);
    REQUIRE(stand.outfit().give(stand.fighter, potions(stand, 5)) == 5);
    REQUIRE(
        stand.outfit().give(stand.fighter, stand.items().plain(*stand.items().find("cloth"))) == 1
    );

    REQUIRE(stand.outfit().stow(stand.fighter, 0, 0).has_value());
    REQUIRE(stand.worn().get_pocket(0).has_value());
    CHECK(stand.worn().get_pocket(0)->count == 3);
    CHECK(stand.world.get<game::inventory_component>(stand.fighter).get_bag()[0]->count == 2);

    const auto full = stand.outfit().stow(stand.fighter, 0, 0);
    REQUIRE_FALSE(full.has_value());
    CHECK(full.error() == game::wear_refusal::no_room);

    const auto cloth = stand.outfit().stow(stand.fighter, 1, 0);
    REQUIRE_FALSE(cloth.has_value());
    CHECK(cloth.error() == game::wear_refusal::not_pocketable);

    const auto closed = stand.outfit().stow(stand.fighter, 0, 1);
    REQUIRE_FALSE(closed.has_value());
    CHECK(closed.error() == game::wear_refusal::locked);

    stand.outfit().open_pockets(stand.fighter, 4);
    REQUIRE(stand.outfit().stow(stand.fighter, 0, 3).has_value());
    CHECK(stand.worn().get_pocket(3)->count == 2);
    stand.outfit().open_pockets(stand.fighter, 1);
    CHECK_FALSE(stand.worn().get_pocket(3).has_value());
    CHECK(stand.worn().get_pocket(0)->count == 3);
    CHECK(stand.world.get<game::inventory_component>(stand.fighter).get_bag()[0]->count == 2);
}

TEST_CASE(
    "a potion picked up tops up the pocket that holds its kind, the rest goes to the bag",
    "[game][outfit][pockets]"
) {
    wardrobe stand;
    REQUIRE(stand.outfit().give(stand.fighter, potions(stand, 1)) == 1);
    REQUIRE(stand.outfit().stow(stand.fighter, 0, 0).has_value());
    REQUIRE(stand.in_bag() == 0);

    CHECK(stand.outfit().room_for(stand.fighter, potions(stand, 4)) == 4);
    REQUIRE(stand.outfit().give(stand.fighter, potions(stand, 4)) == 4);
    CHECK(stand.worn().get_pocket(0)->count == 3);
    REQUIRE(stand.in_bag() == 1);
    CHECK(stand.world.get<game::inventory_component>(stand.fighter).get_bag()[0]->count == 2);

    const float32 load = stand.worn().load;
    CHECK(
        load ==
        Catch::Approx(5.0F * stand.items().kind(*stand.items().find("potion_1")).stats.weight)
    );
}

TEST_CASE(
    "a potion heals its own number and is not drunk at full health", "[game][outfit][pockets]"
) {
    wardrobe stand;
    stand.world.system<game::fighter_system>().become(stand.fighter, class_named("warrior"));
    REQUIRE(stand.outfit().give(stand.fighter, potions(stand, 2)) == 2);
    REQUIRE(stand.outfit().stow(stand.fighter, 0, 0).has_value());

    const auto& vigor  = stand.world.get<game::health_component>(stand.fighter);
    const int32 most   = vigor.max_health;
    const auto at_full = stand.outfit().use_pocket(stand.fighter, 0);
    REQUIRE_FALSE(at_full.has_value());
    CHECK(at_full.error() == game::pocket_refusal::full_health);
    CHECK(stand.worn().get_pocket(0)->count == 2);

    static_cast<void>(wound(stand));
    static_cast<void>(wound(stand));
    const int32 hurt = wound(stand);
    REQUIRE(hurt + 40 < most);
    REQUIRE(stand.outfit().use_pocket(stand.fighter, 0).has_value());
    CHECK(stand.world.get<game::health_component>(stand.fighter).health == hurt + 40);
    CHECK(stand.worn().get_pocket(0)->count == 1);

    const auto closed = stand.outfit().use_pocket(stand.fighter, 1);
    REQUIRE_FALSE(closed.has_value());
    CHECK(closed.error() == game::pocket_refusal::locked);
    static_cast<void>(wound(stand));
    REQUIRE(stand.outfit().use_pocket(stand.fighter, 0).has_value());
    const auto empty = stand.outfit().use_pocket(stand.fighter, 0);
    REQUIRE_FALSE(empty.has_value());
    CHECK(empty.error() == game::pocket_refusal::empty);
}

TEST_CASE(
    "the key of a pocket drinks from it", "[game][outfit][pockets]"
) {
    wardrobe stand;
    stand.world.system<game::fighter_system>().become(stand.fighter, class_named("warrior"));
    stand.world.system<client::local_control_system>().control_locally(stand.fighter);
    REQUIRE(stand.outfit().give(stand.fighter, potions(stand, 1)) == 1);
    REQUIRE(stand.outfit().stow(stand.fighter, 0, 0).has_value());
    static_cast<void>(wound(stand));

    auto& keys = stand.world.system<client::local_control_system>().mapper();
    keys.key(keyboard::keys::KEY_1, true);
    stand.world.step();
    keys.key(keyboard::keys::KEY_1, false);
    stand.world.step();
    CHECK_FALSE(stand.worn().get_pocket(0).has_value());
}

TEST_CASE(
    "the gear screen moves things between the bag and the pockets and throws from a pocket",
    "[game][outfit][pockets]"
) {
    wardrobe stand;
    REQUIRE(stand.outfit().give(stand.fighter, potions(stand, 2)) == 2);
    using place     = game::inventory_cell::place;
    const auto move = [&](game::inventory_cell from, game::inventory_cell to) {
        game::inventory_choice chosen;
        chosen.what = game::inventory_choice::kind::move;
        chosen.from = from;
        chosen.to   = to;
        return game::apply_inventory_choice(
            stand.world, stand.fighter, ecs::invalid_entity, chosen
        );
    };

    REQUIRE(
        move({.where = place::bag, .index = 0}, {.where = place::pocket, .index = 0}).has_value()
    );
    CHECK(stand.worn().get_pocket(0)->count == 2);
    CHECK(stand.in_bag() == 0);

    REQUIRE(
        move({.where = place::pocket, .index = 0}, {.where = place::bag, .index = 5}).has_value()
    );
    CHECK_FALSE(stand.worn().get_pocket(0).has_value());
    CHECK(stand.world.get<game::inventory_component>(stand.fighter).get_bag()[5]->count == 2);

    const auto worn =
        move({.where = place::worn, .index = 0}, {.where = place::pocket, .index = 0});
    REQUIRE_FALSE(worn.has_value());
    CHECK(worn.error() == game::wear_refusal::not_pocketable);

    REQUIRE(
        move({.where = place::bag, .index = 5}, {.where = place::pocket, .index = 0}).has_value()
    );
    game::inventory_choice thrown;
    thrown.what = game::inventory_choice::kind::throw_away;
    thrown.from = {.where = place::pocket, .index = 0};
    REQUIRE(
        game::apply_inventory_choice(stand.world, stand.fighter, ecs::invalid_entity, thrown)
            .has_value()
    );
    CHECK_FALSE(stand.worn().get_pocket(0).has_value());
    uint32 lying = 0;
    stand.world.for_each<game::dropped_component>([&](ecs::entity, const game::dropped_component&) {
        ++lying;
    });
    CHECK(lying == 1);
}
