#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

import std;

import vw.core;
import vw.game;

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

auto items_of_game() -> game::item_catalog {
    auto items = game::item_catalog::load(std::string{VW_ASSET_DIR} + "/data/items.json");
    REQUIRE(items.has_value());
    return std::move(*items);
}

auto rules_from(
    std::string_view text, const game::item_catalog& items
) -> game::loot_catalog {
    auto made = game::loot_catalog::parse(text, items, classes_of_game());
    if (!made) {
        FAIL(made.error());
    }
    return std::move(*made);
}

constexpr std::string_view layered = R"({
  "tables": {
    "bones": [ { "item": "cloth", "count": 2 } ],
    "elite_bones": [ { "item": "iron", "count": 3 } ],
    "anyone": [ { "item": "wood" } ],
    "marsh": [ { "item": "spark" } ],
    "deep": [ { "item": "clot" } ]
  },
  "rules": [
    { "origin": "creature", "who": "skeleton", "rank": "elite", "table": "elite_bones" },
    { "origin": "creature", "who": "skeleton", "table": "bones" },
    { "region": "rotten_marsh", "extra": true, "table": "marsh" },
    { "floor": [2, 9], "extra": true, "table": "deep" },
    { "origin": "creature", "table": "anyone" }
  ]
})";

auto ids_of(
    const game::item_catalog& items, std::span<const game::item> things
) -> std::vector<std::string> {
    std::vector<std::string> ids;
    for (const game::item& one : things) {
        ids.push_back(items.kind(one.kind).id);
    }
    return ids;
}

}  // namespace

TEST_CASE(
    "the loot rules of the game load against its items", "[game][loot]"
) {
    const auto items = items_of_game();
    const auto loot  = game::loot_catalog::load(
        std::string{VW_ASSET_DIR} + "/data/loot.json", items, classes_of_game()
    );
    if (!loot) {
        FAIL(loot.error());
    }
    CHECK(loot->class_share() == Catch::Approx(0.75F));
    CHECK(loot->last_common_tier() == 2);

    std::vector<uint32> chosen;
    loot->tables_for({.origin = game::loot_origin::creature, .who = "skeleton"}, chosen);
    REQUIRE(chosen.size() == 1);
    CHECK(loot->tables()[chosen.front()].id == "skeleton");
    loot->tables_for(
        {.origin = game::loot_origin::creature, .who = "skeleton", .arms = game::item_kind::bow},
        chosen
    );
    REQUIRE(chosen.size() == 2);
    CHECK(loot->tables()[chosen[0]].id == "skeleton");
    CHECK(loot->tables()[chosen[1]].id == "quiver");
    loot->tables_for({.origin = game::loot_origin::chest}, chosen);
    REQUIRE(chosen.size() == 1);
    CHECK(loot->tables()[chosen.front()].id == "treasury");
    loot->tables_for({.origin = game::loot_origin::chest, .who = "cache"}, chosen);
    REQUIRE(chosen.size() == 1);
    CHECK(loot->tables()[chosen.front()].id == "cache");
    loot->tables_for({.origin = game::loot_origin::creature, .who = "zombie"}, chosen);
    CHECK(chosen.empty());
}

TEST_CASE(
    "the first rule that suits gives the table and every extra rule adds its own", "[game][loot]"
) {
    const auto items = items_of_game();
    const auto loot  = rules_from(layered, items);
    game::dice dice{1, game::dice_stream::loot};
    std::vector<game::item> got;

    loot.roll({.who = "skeleton"}, items, classes_of_game().get(game::class_kind::none), dice, got);
    CHECK(ids_of(items, got) == std::vector<std::string>{"cloth"});
    CHECK(got.front().count == 2);

    got.clear();
    loot.roll(
        {.who = "skeleton", .rank = game::loot_rank::elite},
        items,
        classes_of_game().get(game::class_kind::none),
        dice,
        got
    );
    CHECK(ids_of(items, got) == std::vector<std::string>{"iron"});

    got.clear();
    loot.roll({.who = "zombie"}, items, classes_of_game().get(game::class_kind::none), dice, got);
    CHECK(ids_of(items, got) == std::vector<std::string>{"wood"});

    got.clear();
    loot.roll(
        {.who = "skeleton", .place = {.floor = 3}, .region = "rotten_marsh"},
        items,
        classes_of_game().get(game::class_kind::none),
        dice,
        got
    );
    CHECK(ids_of(items, got) == std::vector<std::string>{"cloth", "spark", "clot"});

    got.clear();
    loot.roll(
        {.origin = game::loot_origin::chest, .place = {.floor = 1}},
        items,
        classes_of_game().get(game::class_kind::none),
        dice,
        got
    );
    CHECK(got.empty());
}

TEST_CASE(
    "a count above the stack limit falls as several stacks", "[game][loot]"
) {
    const auto items = items_of_game();
    const auto loot  = rules_from(
        R"({ "tables": { "pile": [ { "item": "spark", "count": 12 } ] }, "rules": [ { "table": "pile" } ] })",
        items
    );
    game::dice dice{1, game::dice_stream::loot};
    std::vector<game::item> got;
    loot.roll({}, items, classes_of_game().get(game::class_kind::none), dice, got);
    REQUIRE(got.size() == 3);
    CHECK(got[0].count == 5);
    CHECK(got[1].count == 5);
    CHECK(got[2].count == 2);
}

TEST_CASE(
    "a chance decides how often an entry falls", "[game][loot]"
) {
    const auto items = items_of_game();
    const auto loot  = rules_from(
        R"({ "tables": { "rare": [ { "chance": 0.25, "item": "spark" } ] }, "rules": [ { "table": "rare" } ] })",
        items
    );
    game::dice dice{7, game::dice_stream::loot};
    std::vector<game::item> got;
    for (int32 turn = 0; turn < 4000; ++turn) {
        loot.roll({}, items, classes_of_game().get(game::class_kind::none), dice, got);
    }
    CHECK(static_cast<float32>(got.size()) / 4000.0F == Catch::Approx(0.25F).margin(0.03F));
}

TEST_CASE(
    "three quarters of the gear carry the attribute of the class it falls to", "[game][loot]"
) {
    const auto items = items_of_game();
    const auto loot  = rules_from(
        R"({ "gear": { "class_share": 0.75 },
             "tables": { "kit": [ { "gear": [79, 20, 1] } ] }, "rules": [ { "table": "kit" } ] })",
        items
    );
    const auto& lines = items.rules().line_attributes;
    game::dice dice{11, game::dice_stream::loot};
    for (const game::class_def& one : classes_of_game().defs()) {
        const game::class_gear& wearer = one.gear;
        std::vector<game::item> got;
        for (int32 turn = 0; turn < 4000; ++turn) {
            loot.roll({}, items, one, dice, got);
        }
        REQUIRE(got.size() == 4000);
        const auto own = std::ranges::count(got, wearer.attribute, &game::item::attribute);
        CHECK(static_cast<float32>(own) / 4000.0F == Catch::Approx(0.75F).margin(0.03F));

        int32 armour  = 0;
        int32 natural = 0;
        for (const game::item& one : got) {
            const game::item_template& kind = items.kind(one.kind);
            if (one.attribute != wearer.attribute) {
                continue;
            }
            if (kind.wear.line == game::armor_line::none) {
                CHECK(wearer.allows(kind));
                continue;
            }
            ++armour;
            natural += lines[std::to_underlying(kind.wear.line)] == wearer.attribute ? 1 : 0;
        }
        const float32 share = static_cast<float32>(natural) / static_cast<float32>(armour);
        CHECK(share == Catch::Approx(0.8F).margin(0.03F));
        for (const game::item& one : got) {
            const game::item_template& kind = items.kind(one.kind);
            CHECK(kind.is_worn());
            CHECK(kind.wear.slot != game::item_slot::back);
            CHECK(kind.stats.tier == 1);
        }
    }
}

TEST_CASE(
    "a slot falls as often with several styles in it as with one", "[game][loot]"
) {
    const auto items = game::item_catalog::parse(R"({
      "rules": {
        "base_spread": 0.1,
        "attribute_units": {"uncommon": [1, 1, 2, 2, 3], "rare": [0, 3, 4, 5, 7]},
        "first_tier": {"uncommon": 1, "rare": 2},
        "crit": {"roll_chance": 1.0, "uncommon": [0.02, 0.04], "rare": [0.04, 0.06]}
      },
      "items": {
        "helmet_heavy_templar_1": {"slot": "head", "line": "heavy", "tier": 1, "armor": 5, "weight": 3, "prefabs": ["p"]},
        "helmet_heavy_boar_1": {"slot": "head", "line": "heavy", "tier": 1, "armor": 5, "weight": 3, "prefabs": ["p"]},
        "helmet_heavy_kettle_1": {"slot": "head", "line": "heavy", "tier": 1, "armor": 5, "weight": 3, "prefabs": ["p"]},
        "chestplate_heavy_1": {"slot": "body", "line": "heavy", "tier": 1, "armor": 15, "weight": 10, "prefabs": ["p"]}
      }
    })");
    REQUIRE(items.has_value());
    const auto loot = rules_from(
        R"({ "tables": { "kit": [ { "gear": [1, 0, 0] } ] }, "rules": [ { "table": "kit" } ] })",
        *items
    );
    game::dice dice{5, game::dice_stream::loot};
    std::vector<game::item> got;
    for (int32 turn = 0; turn < 4000; ++turn) {
        loot.roll({}, *items, classes_of_game().get(game::class_kind::none), dice, got);
    }
    REQUIRE(got.size() == 4000);
    const auto heads = std::ranges::count_if(got, [&](const game::item& one) {
        return items->kind(one.kind).wear.slot == game::item_slot::head;
    });
    CHECK(static_cast<float32>(heads) / 4000.0F == Catch::Approx(0.5F).margin(0.03F));
    const auto boars =
        std::ranges::count(got, *items->find("helmet_heavy_boar_1"), &game::item::kind);
    CHECK(static_cast<float32>(boars) / 4000.0F == Catch::Approx(0.5F / 3.0F).margin(0.03F));
}

TEST_CASE(
    "the weights of an entry set how rare the gear is", "[game][loot]"
) {
    const auto items = items_of_game();
    const auto loot  = rules_from(
        R"({ "tables": { "kit": [ { "gear": [60, 40, 0] } ] }, "rules": [ { "table": "kit" } ] })",
        items
    );
    game::dice dice{3, game::dice_stream::loot};
    std::vector<game::item> got;
    for (int32 turn = 0; turn < 4000; ++turn) {
        loot.roll({}, items, classes_of_game().get(game::class_kind::none), dice, got);
    }
    const auto green = std::ranges::count(got, game::item_rarity::uncommon, &game::item::rarity);
    CHECK(static_cast<float32>(green) / 4000.0F == Catch::Approx(0.4F).margin(0.03F));
    CHECK(std::ranges::count(got, game::item_rarity::rare, &game::item::rarity) == 0);
}

TEST_CASE(
    "gear of a tier nobody made falls as nothing", "[game][loot]"
) {
    const auto items = items_of_game();
    const auto loot  = rules_from(
        R"({ "tables": { "kit": [ { "gear": [1, 0, 0] } ] }, "rules": [ { "table": "kit" } ] })",
        items
    );
    game::dice dice{3, game::dice_stream::loot};
    std::vector<game::item> got;
    loot.roll({.tier = 5}, items, classes_of_game().get(game::class_kind::none), dice, got);
    CHECK(got.empty());
}

TEST_CASE(
    "loot rules with a mistake are refused with the place of it", "[game][loot]"
) {
    const auto items   = items_of_game();
    const auto refused = [&](std::string_view text, std::string_view about) {
        const auto made = game::loot_catalog::parse(text, items, classes_of_game());
        REQUIRE_FALSE(made.has_value());
        INFO(made.error());
        CHECK(made.error().contains(about));
    };
    refused(R"({ "tables": { "a": [ { "item": "nothing" } ] }, "rules": [] })", "not an item");
    refused(
        R"({ "tables": { "a": [ { "item": "cloth", "gear": [1, 0, 0] } ] }, "rules": [] })",
        "either"
    );
    refused(R"({ "tables": { "a": [ { "gear": [0, 0, 0] } ] }, "rules": [] })", "weight");
    refused(
        R"({ "tables": { "a": [ { "item": "cloth", "chance": 2 } ] }, "rules": [] })", "chance"
    );
    refused(
        R"({ "tables": { "a": [ { "item": "cloth", "count": [3, 1] } ] }, "rules": [] })", "above"
    );
    refused(R"({ "tables": { "a": [ { "item": "cloth", "luck": 1 } ] }, "rules": [] })", "luck");
    refused(R"({ "tables": {}, "rules": [ { "table": "gone" } ] })", "not a loot table");
    refused(R"({ "tables": { "a": [] }, "rules": [ { "rank": "king", "table": "a" } ] })", "king");
    refused(R"({ "tables": { "a": [] }, "rules": [ { "arms": "axe", "table": "a" } ] })", "axe");
    refused(
        R"({ "tables": { "a": [ { "item": "cloth", "older_chance": 0.5 } ] }, "rules": [] })",
        "gear only"
    );
    refused(
        R"({ "tables": { "a": [ { "gear": [1, 0, 0], "older_chance": 2 } ] }, "rules": [] })",
        "0 to 1"
    );
    refused(R"({ "tables": { "a": [] }, "rules": [ { "tier": 9, "table": "a" } ] })", "1 to 5");
    refused(
        R"({ "tables": { "a": [ { "item": "cloth", "class_chance": { "mage": 1 } } ] }, "rules": [] })",
        "mage"
    );
    refused(
        R"({ "tables": { "a": [ { "item": "cloth", "class_chance": { "archer": 3 } } ] }, "rules": [] })",
        "0 to 1"
    );
}

TEST_CASE(
    "an entry may fall more often to one class than to the others", "[game][loot]"
) {
    const auto items = items_of_game();
    const auto loot  = rules_from(
        R"({ "tables": { "quiver": [ { "chance": 0.25, "class_chance": { "archer": 0.6 }, "item": "arrows" } ] },
             "rules": [ { "table": "quiver" } ] })",
        items
    );
    const auto share_for = [&](game::class_kind cls) {
        game::dice dice{5, game::dice_stream::loot};
        std::vector<game::item> got;
        for (int32 turn = 0; turn < 4000; ++turn) {
            loot.roll({}, items, classes_of_game().get(cls), dice, got);
        }
        return static_cast<float32>(got.size()) / 4000.0F;
    };
    CHECK(share_for(game::class_kind::none) == Catch::Approx(0.25F).margin(0.03F));
    CHECK(share_for(class_named("warrior")) == Catch::Approx(0.25F).margin(0.03F));
    CHECK(share_for(class_named("archer")) == Catch::Approx(0.6F).margin(0.03F));
}

TEST_CASE(
    "a rule may ask what the creature holds", "[game][loot]"
) {
    const auto items = items_of_game();
    const auto loot  = rules_from(
        R"({ "tables": { "bones": [ { "item": "cloth" } ], "quiver": [ { "item": "arrows", "count": 3 } ] },
             "rules": [ { "who": "skeleton", "table": "bones" },
                        { "who": "skeleton", "arms": "bow", "extra": true, "table": "quiver" } ] })",
        items
    );
    game::dice dice{1, game::dice_stream::loot};
    std::vector<game::item> got;
    loot.roll(
        {.who = "skeleton", .arms = game::item_kind::sword},
        items,
        classes_of_game().get(game::class_kind::none),
        dice,
        got
    );
    CHECK(ids_of(items, got) == std::vector<std::string>{"cloth"});

    got.clear();
    loot.roll(
        {.who = "skeleton", .arms = game::item_kind::bow},
        items,
        classes_of_game().get(game::class_kind::none),
        dice,
        got
    );
    CHECK(ids_of(items, got) == std::vector<std::string>{"cloth", "arrows"});
    CHECK(got.back().count == 3);
}

TEST_CASE(
    "gear with an older chance falls a tier lower that often, and never below the first",
    "[game][loot]"
) {
    const auto items = items_of_game();
    const auto loot  = rules_from(
        R"({ "tables": { "kit": [ { "gear": [1, 0, 0], "older_chance": 0.25 } ] }, "rules": [ { "table": "kit" } ] })",
        items
    );
    game::dice dice{9, game::dice_stream::loot};
    std::vector<game::item> got;
    for (int32 turn = 0; turn < 4000; ++turn) {
        loot.roll({.tier = 3}, items, classes_of_game().get(game::class_kind::none), dice, got);
    }
    CHECK(static_cast<float32>(got.size()) / 4000.0F == Catch::Approx(0.25F).margin(0.03F));
    CHECK(std::ranges::all_of(got, [&](const game::item& one) {
        return items.kind(one.kind).stats.tier == 2;
    }));

    got.clear();
    for (int32 turn = 0; turn < 400; ++turn) {
        loot.roll({.tier = 1}, items, classes_of_game().get(game::class_kind::none), dice, got);
    }
    CHECK(got.size() == 400);
}

TEST_CASE(
    "the debug table of the arena throws gear of both tiers and blue only on the second",
    "[game][loot]"
) {
    const auto items = items_of_game();
    const auto loot  = game::loot_catalog::load(
        std::string{VW_ASSET_DIR} + "/data/loot.json", items, classes_of_game()
    );
    if (!loot) {
        FAIL(loot.error());
    }
    game::dice dice{17, game::dice_stream::loot};
    std::vector<game::item> got;
    for (int32 turn = 0; turn < 400; ++turn) {
        loot->roll(
            {.who = "debug", .tier = 2},
            items,
            classes_of_game().get(game::class_kind::none),
            dice,
            got
        );
    }
    std::array<int32, 3> by_tier{};
    int32 blue_second = 0;
    for (const game::item& one : got) {
        const game::item_template& kind = items.kind(one.kind);
        if (!kind.is_worn()) {
            continue;
        }
        ++by_tier[std::min<std::size_t>(kind.stats.tier, 2)];
        if (kind.stats.tier == 1) {
            CHECK(one.rarity != game::item_rarity::rare);
        } else if (one.rarity == game::item_rarity::rare) {
            ++blue_second;
        }
    }
    const auto gear = static_cast<float32>(by_tier[1] + by_tier[2]);
    REQUIRE(gear > 0.0F);
    CHECK(static_cast<float32>(by_tier[2]) / gear == Catch::Approx(0.5F).margin(0.06F));
    CHECK(blue_second > 0);
}
