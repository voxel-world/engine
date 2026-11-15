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

auto shipped() -> game::item_catalog {
    auto loaded = game::item_catalog::load(std::string{VW_ASSET_DIR} + "/data/items.json");
    REQUIRE(loaded.has_value());
    return std::move(*loaded);
}

constexpr std::string_view two_tiers = R"({
  "rules": {
    "base_spread": 0.1,
    "attribute_units": {"uncommon": [1, 1, 2, 2, 3], "rare": [0, 3, 4, 5, 7]},
    "first_tier": {"uncommon": 1, "rare": 2},
    "crit": {"roll_chance": 1.0, "uncommon": [0.02, 0.04], "rare": [0.04, 0.06]}
  },
  "items": {
    "sword_2": {"slot": "weapon", "holds": "sword", "tier": 2, "damage": 16, "weight": 3},
    "bow_2": {"slot": "weapon", "holds": "bow", "tier": 2, "damage": 16, "weight": 2, "two_handed": true},
    "helmet_heavy_2": {"slot": "head", "line": "heavy", "tier": 2, "armor": 8, "vitality": 2, "weight": 3, "prefabs": ["p"]}
  }
})";

}  // namespace

TEST_CASE(
    "the shipped catalog holds the first tier of gear for both lines", "[game][items]"
) {
    const auto catalog = shipped();
    CHECK(catalog.kinds().size() == 68);

    const auto sword = catalog.find("sword_1");
    REQUIRE(sword.has_value());
    CHECK(catalog.kind(*sword).stats.damage == 10.0F);
    CHECK(catalog.kind(*sword).wear.holds == game::item_kind::sword);
    CHECK(catalog.kind(*sword).wear.slot == game::item_slot::weapon);

    const auto gloves = catalog.find("gloves_medium_1");
    REQUIRE(gloves.has_value());
    CHECK(catalog.kind(*gloves).wear.line == game::armor_line::medium);
    CHECK(catalog.kind(*gloves).looks.prefabs.size() == 2);
    CHECK_FALSE(catalog.find("gloves_light_1").has_value());

    float32 heavy  = 0.0F;
    float32 medium = 0.0F;
    for (const auto& kind : catalog.kinds()) {
        const bool first = kind.stats.tier == 1;
        heavy += first && kind.wear.line == game::armor_line::heavy ? kind.stats.armor : 0.0F;
        medium += first && kind.wear.line == game::armor_line::medium ? kind.stats.armor : 0.0F;
        for (const std::string& prefab : kind.looks.prefabs) {
            INFO(prefab);
            CHECK(
                std::filesystem::exists(std::string{VW_ASSET_DIR} + "/prefabs/" + prefab + ".vox")
            );
        }
    }
    CHECK(heavy == 108.0F);
    CHECK(medium == 61.0F);
}

TEST_CASE(
    "the shipped catalog holds the second tier of gear on the models of the first", "[game][items]"
) {
    const auto catalog = shipped();
    const auto kind_of = [&](std::string_view id) -> const game::item_template& {
        const auto found = catalog.find(id);
        REQUIRE(found.has_value());
        return catalog.kind(*found);
    };

    CHECK(kind_of("sword_2").stats.damage == 16.0F);
    CHECK(kind_of("bow_2").stats.damage == 16.0F);
    CHECK(kind_of("bow_2").wear.two_handed);
    CHECK(kind_of("shield_2").stats.block_threshold == 48.0F);
    CHECK(kind_of("shield_2").stats.block_durability == 190.0F);

    float32 heavy    = 0.0F;
    float32 medium   = 0.0F;
    std::size_t worn = 0;
    for (const auto& kind : catalog.kinds()) {
        if (kind.stats.tier != 2 || !kind.is_worn() || kind.wear.slot == game::item_slot::back) {
            continue;
        }
        ++worn;
        INFO(kind.id);
        std::string first_id             = kind.id;
        first_id.back()                  = '1';
        const game::item_template& first = kind_of(first_id);
        CHECK(kind.wear.slot == first.wear.slot);
        CHECK(kind.wear.holds == first.wear.holds);
        CHECK(kind.wear.line == first.wear.line);
        CHECK(kind.stats.weight == first.stats.weight);
        REQUIRE(kind.looks.prefabs.size() == first.looks.prefabs.size());
        for (std::size_t part = 0; part < kind.looks.prefabs.size(); ++part) {
            std::string second = first.looks.prefabs[part];
            second.back()      = '2';
            CHECK(kind.looks.prefabs[part] == second);
        }
        if (kind.wear.line != game::armor_line::none) {
            CHECK(kind.stats.vitality == 2);
        }
        heavy += kind.wear.line == game::armor_line::heavy ? kind.stats.armor : 0.0F;
        medium += kind.wear.line == game::armor_line::medium ? kind.stats.armor : 0.0F;
    }
    CHECK(worn == 27);
    CHECK(heavy == 172.0F);
    CHECK(medium == 95.0F);
}

TEST_CASE(
    "blue gear of the second tier carries both its attribute and vitality", "[game][items]"
) {
    const auto catalog = shipped();
    game::dice dice{11, game::dice_stream::loot};
    const auto kinds = catalog.kinds();
    for (std::size_t index = 0; index < kinds.size(); ++index) {
        const game::item_template& kind = kinds[index];
        if (!kind.is_worn() || kind.wear.slot == game::item_slot::back) {
            continue;
        }
        INFO(kind.id);
        for (int32 turn = 0; turn < 20; ++turn) {
            const game::item made =
                catalog.roll(static_cast<uint32>(index), game::item_rarity::rare, dice);
            if (kind.stats.tier == 1) {
                CHECK(made.rarity == game::item_rarity::uncommon);
                continue;
            }
            CHECK(made.rarity == game::item_rarity::rare);
            CHECK(made.main_attribute >= 1);
            CHECK(made.vitality_bonus >= 1);
        }
    }
}

TEST_CASE(
    "a catalog that does not describe items is refused with the place", "[game][items]"
) {
    CHECK_FALSE(game::item_catalog::parse("{}").has_value());
    CHECK_FALSE(game::item_catalog::parse("nonsense").has_value());

    const auto bad_slot = game::item_catalog::parse(
        std::string{two_tiers}.replace(std::string{two_tiers}.find("\"weapon\""), 8, "\"pocket\"")
    );
    REQUIRE_FALSE(bad_slot.has_value());
    CHECK(bad_slot.error().contains("sword_2"));

    const std::string armour_without_prefab = R"({
      "rules": {"attribute_units": {"uncommon": [1,1,2,2,3], "rare": [0,3,4,5,7]},
                "first_tier": {"uncommon": 1, "rare": 2},
                "crit": {"uncommon": [0.02, 0.04], "rare": [0.04, 0.06]}},
      "items": {"hat": {"slot": "head", "line": "heavy", "tier": 1, "armor": 5}}
    })";
    CHECK_FALSE(game::item_catalog::parse(armour_without_prefab).has_value());
}

TEST_CASE(
    "a rolled item stays within a tenth of its base", "[game][items]"
) {
    const auto catalog = *game::item_catalog::parse(two_tiers);
    const auto sword   = *catalog.find("sword_2");
    game::dice dice{11, game::dice_stream::loot};

    float32 lowest  = 1000.0F;
    float32 highest = 0.0F;
    for (int32 count = 0; count < 400; ++count) {
        const game::item made = catalog.roll(sword, game::item_rarity::common, dice);
        lowest                = std::min(lowest, made.damage);
        highest               = std::max(highest, made.damage);
        CHECK(made.main_attribute == 0);
        CHECK(made.vitality_bonus == 0);
        CHECK(made.crit_chance == 0.0F);
    }
    CHECK(lowest == 14.0F);
    CHECK(highest == 18.0F);

    const game::item plain = catalog.plain(sword);
    CHECK(plain.damage == 16.0F);
    CHECK(plain.rarity == game::item_rarity::common);
}

TEST_CASE(
    "rarity gives attribute units: green to one attribute, blue split between two", "[game][items]"
) {
    const auto catalog = *game::item_catalog::parse(two_tiers);
    const auto sword   = *catalog.find("sword_2");
    const auto bow     = *catalog.find("bow_2");
    const auto helmet  = *catalog.find("helmet_heavy_2");
    game::dice dice{5, game::dice_stream::loot};

    bool to_main     = false;
    bool to_vitality = false;
    for (int32 count = 0; count < 200; ++count) {
        const game::item green = catalog.roll(sword, game::item_rarity::uncommon, dice);
        CHECK(green.main_attribute + green.vitality_bonus == 1);
        to_main     = to_main || green.main_attribute == 1;
        to_vitality = to_vitality || green.vitality_bonus == 1;
        CHECK(green.crit_chance >= 0.02F);
        CHECK(green.crit_chance <= 0.04F);

        const game::item blue = catalog.roll(sword, game::item_rarity::rare, dice);
        CHECK(blue.main_attribute + blue.vitality_bonus == 3);
        CHECK(blue.main_attribute >= 1);
        CHECK(blue.vitality_bonus >= 1);
        CHECK(blue.crit_chance >= 0.04F);
        CHECK(blue.crit_chance <= 0.06F);

        const game::item two_hands = catalog.roll(bow, game::item_rarity::rare, dice);
        CHECK(two_hands.main_attribute + two_hands.vitality_bonus == 6);

        CHECK(catalog.roll(helmet, game::item_rarity::rare, dice).crit_chance == 0.0F);
    }
    CHECK(to_main);
    CHECK(to_vitality);
}

TEST_CASE(
    "a rarity that does not drop at a tier falls to the one below", "[game][items]"
) {
    const auto catalog = shipped();
    const auto sword   = *catalog.find("sword_1");
    game::dice dice{3, game::dice_stream::loot};

    CHECK(catalog.highest_rarity(1, game::item_rarity::rare) == game::item_rarity::uncommon);
    CHECK(catalog.highest_rarity(2, game::item_rarity::rare) == game::item_rarity::rare);
    CHECK(catalog.highest_rarity(1, game::item_rarity::common) == game::item_rarity::common);

    const game::item made = catalog.roll(sword, game::item_rarity::rare, dice);
    CHECK(made.rarity == game::item_rarity::uncommon);
    CHECK(made.main_attribute + made.vitality_bonus == 1);
}

TEST_CASE(
    "an item shows its own prefabs unless the showcase arranges them", "[game][items]"
) {
    const auto catalog = shipped();

    const auto& helmet = catalog.kind(*catalog.find("helmet_heavy_templar_1"));
    REQUIRE(helmet.looks.showcase.parts.size() == 1);
    CHECK(helmet.looks.showcase.parts[0].prefab == "p_helmet_heavy_templar_1");
    CHECK(helmet.looks.showcase.yaw_degrees == 28.0F);

    const auto& sword = catalog.kind(*catalog.find("sword_1"));
    REQUIRE(sword.looks.showcase.parts.size() == 1);
    CHECK(sword.looks.showcase.parts[0].prefab == "p_sword");
    CHECK(sword.looks.showcase.roll_degrees == -45.0F);

    const auto& boots = catalog.kind(*catalog.find("boots_medium_1"));
    REQUIRE(boots.looks.showcase.parts.size() == 2);
    CHECK(boots.looks.showcase.parts[0].at.x == 4.5F);
    CHECK_FALSE(boots.looks.showcase.parts[0].mirror);
    CHECK(boots.looks.showcase.parts[1].at.x == -4.5F);
    CHECK(boots.looks.showcase.parts[1].mirror);

    for (const auto& kind : catalog.kinds()) {
        for (const auto& part : kind.looks.showcase.parts) {
            INFO(kind.id << " " << part.prefab);
            CHECK(
                std::filesystem::exists(
                    std::string{VW_ASSET_DIR} + "/prefabs/" + part.prefab + ".vox"
                )
            );
        }
    }
}

TEST_CASE(
    "a showcase that names something unknown or holds no parts is refused", "[game][items]"
) {
    const auto with = [](std::string_view showcase) {
        std::string text{two_tiers};
        const std::string anchor = "\"damage\": 16, \"weight\": 3}";
        const auto at            = text.find(anchor);
        REQUIRE(at != std::string::npos);
        text.replace(at + anchor.size() - 1, 1, std::format(", \"showcase\": {}}}", showcase));
        return game::item_catalog::parse(text);
    };
    const auto turned =
        with(R"({"yaw": 10, "parts": [{"prefab": "p_sword", "turn": [0, 90, 0]}]})");
    REQUIRE(turned.has_value());
    const auto& sword = turned->kind(*turned->find("sword_2"));
    CHECK(sword.looks.showcase.yaw_degrees == 10.0F);
    CHECK(sword.looks.showcase.parts[0].turn_degrees.y == 90.0F);

    CHECK_FALSE(with(R"({"parts": []})").has_value());
    CHECK_FALSE(with(R"({"zoom": 2})").has_value());
    CHECK_FALSE(with(R"({"parts": [{"prefab": "p_sword", "at": [1, 2]}]})").has_value());
    CHECK_FALSE(with(R"({"parts": [{"prefab": "p_sword", "size": 2}]})").has_value());
    CHECK_FALSE(with(R"({"parts": [{"at": [0, 0, 0]}]})").has_value());
}

TEST_CASE(
    "the shipped catalog holds what stacks: materials, gold, arrows and potions", "[game][items]"
) {
    const auto catalog = shipped();
    const std::array stacked{
        "cloth", "leather", "iron", "wood", "spark", "clot", "arrows", "gold", "potion_1"
    };
    for (const std::string_view id : stacked) {
        INFO(id);
        const auto found = catalog.find(id);
        REQUIRE(found.has_value());
        const game::item_template& kind = catalog.kind(*found);
        CHECK_FALSE(kind.is_worn());
        CHECK(kind.stack.bag > 1);
        CHECK(kind.looks.showcase.parts.size() == 1);
        for (const game::class_def& one : classes_of_game().defs()) {
            CHECK_FALSE(one.gear.allows(kind));
        }
    }
    CHECK(catalog.kind(*catalog.find("cloth")).stack.bag == 10);
    CHECK(catalog.kind(*catalog.find("gold")).stack.bag == 50);

    const std::array potions{
        std::tuple{"potion_1", 1U, 40.0F},
        std::tuple{"potion_2", 2U, 64.0F},
        std::tuple{"potion_3", 3U, 102.0F},
    };
    for (const auto& [id, tier, heal] : potions) {
        INFO(id);
        const game::item_template& potion = catalog.kind(*catalog.find(id));
        CHECK(potion.stats.tier == tier);
        CHECK(potion.stack.pocket == 3);
        CHECK(potion.use.effect == game::item_use::heal);
        CHECK(potion.use.amount == heal);
    }
    CHECK(catalog.kind(*catalog.find("sword_1")).stack.bag == 1);

    game::dice dice{7, game::dice_stream::loot};
    const game::item rolled = catalog.roll(*catalog.find("cloth"), game::item_rarity::rare, dice);
    CHECK(rolled.rarity == game::item_rarity::common);
    CHECK(rolled.count == 1);
}

TEST_CASE(
    "a catalog refuses a stack of what is worn and a pocket for what cannot be used",
    "[game][items]"
) {
    const auto with = [](std::string_view described) {
        return game::item_catalog::parse(
            std::format(
                R"({{"rules": {{"attribute_units": {{"uncommon": [1,1,2,2,3], "rare": [0,3,4,5,7]}},
                 "first_tier": {{"uncommon": 1, "rare": 2}},
                 "crit": {{"uncommon": [0.02, 0.04], "rare": [0.04, 0.06]}}}},
                 "items": {{"thing": {}}}}})",
                described
            )
        );
    };
    CHECK(with(R"({"slot": "none", "stack": 10, "prefabs": ["p"]})").has_value());
    CHECK_FALSE(with(R"({"slot": "none", "stack": 10})").has_value());
    CHECK_FALSE(with(R"({"slot": "none", "stack": 0, "prefabs": ["p"]})").has_value());
    CHECK_FALSE(with(R"({"slot": "weapon", "holds": "sword", "tier": 1, "stack": 5})").has_value());
    CHECK_FALSE(
        with(R"({"slot": "none", "stack": 5, "pocket_stack": 3, "prefabs": ["p"]})").has_value()
    );
    CHECK_FALSE(
        with(
            R"({"slot": "none", "stack": 2, "pocket_stack": 3, "use": {"heal": 0.4}, "prefabs": ["p"]})"
        )
            .has_value()
    );
    CHECK_FALSE(
        with(R"({"slot": "none", "stack": 5, "use": {"burn": 1}, "prefabs": ["p"]})").has_value()
    );
    CHECK_FALSE(with(R"({"slot": "weapon", "holds": "sword"})").has_value());
}

TEST_CASE(
    "rarity lifts the floor of the base and keeps its top", "[game][items]"
) {
    std::string text{two_tiers};
    const std::string spread = "\"base_spread\": 0.1,";
    text.replace(
        text.find(spread),
        spread.size(),
        "\"base_spread\": 0.2, \"base_floor\": {\"common\": -0.2, \"uncommon\": -0.1, \"rare\": "
        "0.0},"
    );
    const auto catalog = game::item_catalog::parse(text);
    REQUIRE(catalog.has_value());
    const auto sword = *catalog->find("sword_2");
    game::dice dice{13, game::dice_stream::loot};

    const auto bounds = [&](game::item_rarity rarity) {
        float32 lowest  = 1000.0F;
        float32 highest = 0.0F;
        for (int32 count = 0; count < 600; ++count) {
            const game::item made = catalog->roll(sword, rarity, dice);
            lowest                = std::min(lowest, made.damage);
            highest               = std::max(highest, made.damage);
        }
        return std::pair{lowest, highest};
    };
    CHECK(bounds(game::item_rarity::common) == std::pair{13.0F, 19.0F});
    CHECK(bounds(game::item_rarity::uncommon) == std::pair{14.0F, 19.0F});
    CHECK(bounds(game::item_rarity::rare) == std::pair{16.0F, 19.0F});

    std::string above{two_tiers};
    above.replace(
        above.find(spread), spread.size(), "\"base_spread\": 0.1, \"base_floor\": {\"rare\": 0.3},"
    );
    const auto refused = game::item_catalog::parse(above);
    REQUIRE_FALSE(refused.has_value());
    CHECK(refused.error().contains("base_floor"));
}

TEST_CASE(
    "armour takes the attribute of its line four times in five, a weapon that of its hand",
    "[game][items]"
) {
    const auto catalog = shipped();
    const auto helmet  = *catalog.find("helmet_heavy_templar_1");
    const auto bow     = *catalog.find("bow_1");
    const auto agility = game::attribute_kind::agility;
    game::dice dice{17, game::dice_stream::loot};

    int32 strong = 0;
    for (int32 count = 0; count < 4000; ++count) {
        const game::item made = catalog.roll(helmet, game::item_rarity::uncommon, dice);
        CHECK(made.attribute != game::attribute_kind::none);
        strong += made.attribute == game::attribute_kind::strength ? 1 : 0;
        const game::item shot = catalog.roll(bow, game::item_rarity::uncommon, dice);
        CHECK(shot.attribute == game::attribute_kind::agility);
    }
    CHECK(static_cast<float32>(strong) / 4000.0F == Catch::Approx(0.8F).margin(0.03F));

    const game::item asked = catalog.roll(helmet, game::item_rarity::uncommon, dice, agility);
    CHECK(asked.attribute == game::attribute_kind::agility);
    CHECK(catalog.plain(helmet).attribute == game::attribute_kind::strength);
    CHECK(catalog.plain(*catalog.find("gloves_medium_1")).attribute == agility);
    CHECK(catalog.plain(*catalog.find("shield_1")).attribute == game::attribute_kind::strength);

    const auto character =
        game::character_rules::load(std::string{VW_ASSET_DIR} + "/data/items.json");
    REQUIRE(character.has_value());
    CHECK(character->dash_weight == 10.0F);
    CHECK(character->bag_slots == 8);
}

TEST_CASE(
    "the shipped classes come from classes.json with their numbers, kit and brain",
    "[game][classes]"
) {
    const auto& classes = classes_of_game();
    const auto items    = shipped();
    REQUIRE(classes.defs().size() == 2);

    const auto warrior = classes.find("warrior");
    REQUIRE(warrior.has_value());
    const game::class_def& fighter = classes.get(*warrior);
    CHECK(fighter.resource == game::resource_kind::rage);
    CHECK(fighter.arms == game::loadout::melee);
    CHECK(fighter.dodge == game::dodge_kind::dash);
    CHECK(fighter.steadiness == game::poise::steady);
    CHECK(fighter.armor == 28.0F);
    CHECK(fighter.health == 100);
    CHECK(fighter.gear.attribute == game::attribute_kind::strength);
    CHECK(fighter.gear.carry_capacity == 45.0F);
    CHECK_FALSE(fighter.gear.gathers_arrows);
    REQUIRE(fighter.ability.has_value());
    CHECK(fighter.ability->id == game::ability_id::fury);
    CHECK(fighter.ability->effect == game::effect_kind::fury);
    CHECK(fighter.ability->cost == 50.0F);
    CHECK(fighter.ability->seconds == 8.0F);
    CHECK(fighter.ability->cooldown_seconds == 30.0F);
    CHECK(fighter.brain.behavior == game::brain_behavior::melee);
    CHECK(fighter.brain.melee.charges_heavy);
    REQUIRE(fighter.brain.skills.size() == 5);
    CHECK(fighter.brain.skills.front().dodges);

    const auto archer = classes.find("archer");
    REQUIRE(archer.has_value());
    const game::class_def& shooter = classes.get(*archer);
    CHECK(shooter.resource == game::resource_kind::energy);
    CHECK(shooter.arms == game::loadout::bow);
    CHECK(shooter.armor == 17.0F);
    CHECK(shooter.gear.attribute == game::attribute_kind::agility);
    CHECK(shooter.gear.carry_capacity == 40.0F);
    CHECK(shooter.gear.gathers_arrows);
    REQUIRE(shooter.ability.has_value());
    CHECK(shooter.ability->effect == game::effect_kind::focus);
    CHECK(shooter.ability->seconds == 6.0F);
    CHECK(shooter.brain.behavior == game::brain_behavior::ranged);
    CHECK(shooter.brain.skills.size() == 5);

    for (const game::class_def& one : classes.defs()) {
        for (const std::string& id : one.gear.kit) {
            INFO(one.id << " " << id);
            CHECK(items.find(id).has_value());
        }
    }
    CHECK_FALSE(classes.find("none").has_value());
    CHECK(classes.get(game::class_kind::none).id.empty());
}

TEST_CASE(
    "a class catalog refuses what it does not know", "[game][classes]"
) {
    const auto refused = [](std::string_view text, std::string_view about) {
        const auto made = game::class_catalog::parse(text);
        REQUIRE_FALSE(made.has_value());
        INFO(made.error());
        CHECK(made.error().contains(about));
    };
    refused(R"({ "classes": {} })", "no classes");
    refused(R"({ "classes": { "none": {} } })", "cannot name");
    refused(R"({ "classes": { "mage": { "mana": 1 } } })", "mana");
    refused(R"({ "classes": { "mage": { "resource": "mana" } } })", "mana");
    refused(R"({ "classes": { "mage": { "holds": ["staff"] } } })", "staff");
    refused(
        R"({ "classes": { "mage": { "ability": { "id": "whirl", "effect": "fury" } } } })",
        "not a class ability"
    );
    refused(
        R"({ "classes": { "mage": { "ability": { "id": "fury", "effect": "rage" } } } })",
        "not an effect"
    );
    refused(
        R"({ "classes": { "mage": { "brain": { "skills": [ { "ability": "pin", "dodges": true } ] } } } })",
        "one of the two"
    );
    refused(
        R"({ "classes": { "mage": { "brain": { "skills": [ { "ability": "pin", "cue": "dusk" } ] } } } })",
        "dusk"
    );
}
