#include <catch2/catch_test_macros.hpp>

import std;
import vw.core;

using namespace vw;

TEST_CASE(
    "only air is empty", "[voxels]"
) {
    static_assert(color_ids::air.is_empty());
    REQUIRE(color_id{}.is_empty());
    REQUIRE(color_id{} == color_ids::air);
    REQUIRE(color_ids::air.value == 0);

    REQUIRE_FALSE(color_ids::green[4].is_empty());
    REQUIRE_FALSE(color_ids::amber[6].is_empty());
    REQUIRE_FALSE(color_id{255}.is_empty());
}

TEST_CASE(
    "color identifier equality", "[voxels]"
) {
    REQUIRE(color_ids::green[4] == color_ids::green[4]);
    REQUIRE_FALSE(color_ids::green[4] == color_ids::green[6]);
}

TEST_CASE(
    "a color identifier is one byte", "[voxels]"
) {
    static_assert(sizeof(color_id) == 1);
    static_assert(color_capacity == 256);
}

TEST_CASE(
    "value zero is empty and nothing else is", "[voxels]"
) {
    REQUIRE(color_id{}.is_empty());
    REQUIRE(color_id{0}.is_empty());
    REQUIRE_FALSE(color_id{1}.is_empty());

    REQUIRE(color_ids::green[4].value >= 1);
    REQUIRE(color_ids::blue[0].value >= 1);
}

TEST_CASE(
    "names are unique and resolve back to their voxel", "[voxels]"
) {
    const color_catalog registry;

    std::vector<std::string_view> seen;
    for (const color_def& type : registry.all()) {
        if (type.id == color_ids::air || !registry.known(type.id)) {
            continue;
        }

        REQUIRE(registry.find(type.name) == type.id);
        REQUIRE(std::ranges::find(seen, type.name) == seen.end());
        seen.push_back(type.name);
    }
}

TEST_CASE(
    "find returns nothing for a name outside the catalog", "[voxels]"
) {
    const color_catalog registry;

    REQUIRE_FALSE(registry.find("unobtainium").has_value());
}

TEST_CASE(
    "the color catalog addresses every byte", "[voxels]"
) {
    const color_catalog registry;

    REQUIRE(registry.all().size() == color_capacity);

    uint32 expected = 0;
    for (const color_def& type : registry.all()) {
        REQUIRE(type.id.value == expected);
        ++expected;
    }
}

TEST_CASE(
    "a voxel outside the catalog reads as missing", "[voxels]"
) {
    const color_catalog registry;

    REQUIRE_FALSE(registry.known(color_id{200}));
    REQUIRE(registry.get(color_id{200}).name == "missing");
    REQUIRE(registry.known(color_ids::green[4]));
}

TEST_CASE(
    "the catalog ends where the colours end", "[voxels]"
) {
    const color_catalog registry;

    REQUIRE(registry.known(color_ids::black));
    for (uint32 value = color_ids::black.value + 1U; value < color_capacity; ++value) {
        REQUIRE_FALSE(registry.known(color_id{static_cast<uint8>(value)}));
    }
}

TEST_CASE(
    "a colour's shades sit next to each other", "[voxels]"
) {
    constexpr color_span green = color_ids::green;

    REQUIRE(green.count == 11);
    REQUIRE(green[0].value + 1 == green[1].value);
    REQUIRE(green[1].value + 1 == green[2].value);

    REQUIRE(green.contains(green[0]));
    REQUIRE(green.contains(green[10]));
    REQUIRE_FALSE(green.contains(color_ids::brown[0]));
    REQUIRE_FALSE(green.contains(color_ids::blue[0]));
}

TEST_CASE(
    "picking a shade wraps on the count", "[voxels]"
) {
    constexpr color_span blue = color_ids::blue;

    REQUIRE(blue.pick(0) == blue[0]);
    REQUIRE(blue.pick(11) == blue[0]);
    REQUIRE(blue.pick(12) == blue[1]);
    REQUIRE(blue.pick(1'000'001) == blue[2]);
}

TEST_CASE(
    "empty shade spans pick air and contain no voxels", "[voxels]"
) {
    constexpr auto empty = color_span{200, 0};

    static_assert(empty.size() == 0);
    static_assert(empty[0] == color_ids::air);
    REQUIRE(empty.pick(std::numeric_limits<uint32>::max()) == color_ids::air);
    for (uint32 value = 0; value < color_capacity; ++value) {
        REQUIRE_FALSE(empty.contains(color_id{static_cast<uint8>(value)}));
    }
}

TEST_CASE(
    "shade spans stop at the end of the byte palette", "[voxels]"
) {
    constexpr auto tail = color_span{254, 11};

    static_assert(tail.size() == 2);
    static_assert(tail[0] == color_id{254});
    static_assert(tail[1] == color_id{255});
    static_assert(tail[2] == color_id{254});
    REQUIRE(tail.contains(color_id{254}));
    REQUIRE(tail.contains(color_id{255}));
    REQUIRE_FALSE(tail.contains(color_ids::air));

    auto edited  = color_ids::blue;
    edited.first = color_id{255};
    REQUIRE(edited.size() == 1);
    REQUIRE(edited.pick(200) == color_id{255});
    edited.count = 0;
    REQUIRE(edited.pick(200) == color_ids::air);
}

TEST_CASE(
    "an extension recolours a catalog voxel in place", "[voxels]"
) {
    const color_catalog base;

    const auto recoloured = std::array{color_def{color_ids::green[4], "green_4", colors::red_6}};
    const color_catalog extended{recoloured};

    REQUIRE(extended.all().size() == base.all().size());
    REQUIRE(extended.get(color_ids::green[4]).value == colors::red_6);
}

TEST_CASE(
    "an extension claims a value the catalog left free", "[voxels]"
) {
    constexpr auto modded = color_id{200};
    const auto extra      = std::array{color_def{modded, "mod.thing", colors::blue_10}};

    const color_catalog registry{extra};

    REQUIRE_FALSE(color_catalog{}.known(modded));
    REQUIRE(registry.known(modded));
    REQUIRE(registry.get(modded).name == "mod.thing");
}

TEST_CASE(
    "color catalog names survive their source and copies", "[voxels]"
) {
    const std::string expected(96, 'v');
    color_catalog copied;
    {
        auto extra = std::array{color_def{color_id{200}, expected, colors::blue_10}};
        const color_catalog source{extra};
        extra[0].name.assign(96, 'x');
        REQUIRE(source.get(color_id{200}).name == expected);
        REQUIRE(source.find(expected) == color_id{200});
        copied = source;
    }
    const color_catalog moved{std::move(copied)};
    REQUIRE(moved.get(color_id{200}).name == expected);
    REQUIRE(moved.find(expected) == color_id{200});
}

TEST_CASE(
    "renaming a palette entry removes its previous lookup", "[voxels]"
) {
    const auto extra = std::array{
        color_def{color_ids::green[4], "custom.green", colors::green_4},
        color_def{color_id{200}, "first.name", colors::blue_10},
        color_def{color_id{200}, "second.name", colors::blue_10},
    };
    const color_catalog registry{extra};

    REQUIRE_FALSE(registry.find("green_4").has_value());
    REQUIRE_FALSE(registry.find("first.name").has_value());
    REQUIRE(registry.find("custom.green") == color_ids::green[4]);
    REQUIRE(registry.find("second.name") == color_id{200});
}

TEST_CASE(
    "the groups cover the catalog once each", "[voxels]"
) {
    const color_catalog registry;

    std::array<int32, color_capacity> seen{};

    for (const color_group& group : registry.groups()) {
        for (uint8 offset = 0; offset < group.count; ++offset) {
            ++seen[group.at(offset).value];
        }
    }

    REQUIRE(seen[0] == 0);

    for (const color_def& type : registry.all()) {
        if (type.id == color_ids::air || !registry.known(type.id)) {
            continue;
        }
        REQUIRE(seen[type.id.value] == 1);
    }
}

TEST_CASE(
    "the catalog holds every colour exactly once", "[voxels]"
) {
    const color_catalog registry;

    for (const color& clr : colors::all) {
        const auto held = std::ranges::count_if(registry.all(), [&](const color_def& type) {
            return registry.known(type.id) && type.value == clr;
        });
        REQUIRE(held == 1);
    }
}

TEST_CASE(
    "a group hands out the voxels it spans", "[voxels]"
) {
    constexpr auto group = color_group{"cool", color_ids::blue[0], 22};

    REQUIRE(group.at(0) == color_ids::blue[0]);
    REQUIRE(group.at(5) == color_ids::blue[5]);
    REQUIRE(group.at(11) == color_ids::green[0]);
}

TEST_CASE(
    "material physics is catalog data and debug fall appends without renumbering",
    "[voxels][material]"
) {
    const material_catalog defaults;
    REQUIRE(defaults.find("debug_fall") == material_id{18});
    CHECK(can_read({1, 1}, material_catalog_version));
    const auto& falling = defaults.get(material_ids::debug_fall).physics;
    CHECK(falling.kind == physical_class::granular);
    CHECK(falling.rule == cell_rule::fall_down);
    CHECK(falling.period_ticks == 12);
    CHECK(defaults.simulated().count() == 1);
    CHECK(defaults.get(material_ids::sand).physics.kind == physical_class::granular);
    CHECK(defaults.get(material_ids::gravel).physics.kind == physical_class::granular);
    CHECK(defaults.get(material_ids::lava).physics.kind == physical_class::liquid);
    const std::array definitions{material_def{
        .id      = material_id{202},
        .name    = "test",
        .physics = {
            .kind         = physical_class::liquid,
            .density      = 1.5F,
            .opacity      = 0.25F,
            .period_ticks = 3,
            .rule         = cell_rule::fall_down,
            .reactions    = {{material_ids::ice, material_ids::stone}}
        }
    }};
    const material_catalog custom{definitions};
    CHECK(custom.simulated()[202]);
    CHECK(custom.get(material_id{202}).physics == definitions.front().physics);
    auto invalid                         = definitions;
    invalid.front().physics.period_ticks = 0;
    CHECK_THROWS_AS(material_catalog{invalid}, std::invalid_argument);
}

TEST_CASE(
    "the material table names its rows and keeps the inert one first", "[voxels][material]"
) {
    const material_catalog table;

    REQUIRE(table.all().size() == static_cast<std::size_t>(material_capacity));
    REQUIRE(std::ranges::count_if(table.all(), [&](const material_def& row) {
                return table.known(row.id);
            }) == default_material_defs.size());

    REQUIRE(table.get(material_ids::inert) == material_def{.name = "inert"});
    REQUIRE(table.find("inert") == material_ids::inert);
    REQUIRE(table.find("wood") == material_ids::wood);
    REQUIRE(table.find("leaves") == material_ids::leaves);
    REQUIRE(table.find("glow") == material_ids::glow);
    REQUIRE(table.find("lamp") == material_ids::lamp);
    REQUIRE(table.find("fire") == material_ids::fire);
    REQUIRE_FALSE(table.find("granite").has_value());
    REQUIRE_FALSE(table.find("").has_value());
}

TEST_CASE(
    "terrain materials append to the existing catalog without changing its old ids",
    "[voxels][material]"
) {
    const material_catalog table;
    constexpr std::array names{
        "inert",
        "wood",
        "leaves",
        "glow",
        "lamp",
        "fire",
        "lava",
        "grass",
        "dirt",
        "stone",
        "sand",
        "sandstone",
        "peat",
        "clay",
        "dry_grass",
        "gravel",
        "snow",
        "ice"
    };
    for (std::size_t i = 0; i < names.size(); ++i) {
        CHECK(table.find(names[i]) == material_id{static_cast<uint8>(i)});
    }
    CHECK(can_read({1, 0}, material_catalog_version));
    CHECK_FALSE(can_read(material_catalog_version, {1, 0}));
}

TEST_CASE(
    "the three glowing materials differ in light range and glow", "[voxels][material]"
) {
    const material_catalog table;

    const material_def& glow = table.get(material_ids::glow);
    const material_def& lamp = table.get(material_ids::lamp);
    const material_def& fire = table.get(material_ids::fire);

    REQUIRE(glow.light_range == 0);
    REQUIRE(glow.glow > 0);
    REQUIRE(lamp.light_range == 14);
    REQUIRE(fire.light_range == light_range_max);
    REQUIRE(fire.glow > lamp.glow);
    REQUIRE(table.get(material_ids::lava).light_range == 12);
    REQUIRE(table.find("lava") == material_ids::lava);

    for (const material_def& row : table.all()) {
        REQUIRE((row.light_range == 0 || row.glow > 0));
        REQUIRE(row.glow <= glow_max);
    }
}

TEST_CASE(
    "only leaves sway, and a row past the catalog is inert", "[voxels][material]"
) {
    const material_catalog table;

    const material_set swaying = table.swaying();
    REQUIRE(swaying.count() == 1);
    REQUIRE(swaying.test(material_ids::leaves.value));

    REQUIRE_FALSE(table.known(material_id{200}));
    REQUIRE(table.get(material_id{200}).name.empty());
    REQUIRE(table.emission()[200] == 0);
    REQUIRE(table.emission()[material_ids::lamp.value] == 14 * light_level_step);
    REQUIRE(table.emission()[material_ids::fire.value] == light_range_max * light_level_step);
}

TEST_CASE(
    "material names survive their source and copies", "[voxels][material]"
) {
    const std::string expected(96, 'm');
    material_catalog copied;
    {
        auto rows = std::array{material_def{.name = expected, .light_range = 7, .sways = true}};
        const material_catalog source{rows};
        rows[0].name.assign(96, 'x');
        REQUIRE(source.get(material_id{0}).name == expected);
        copied = source;
    }
    const material_catalog moved{std::move(copied)};
    REQUIRE(moved.find(expected) == material_id{0});
    REQUIRE(moved.get(material_id{0}).name == expected);
    REQUIRE(moved.emission()[0] == light_level_of(7.0F));
    REQUIRE(moved.swaying().test(0));
}

TEST_CASE(
    "the material table rejects rows beyond a byte index", "[voxels][material]"
) {
    const std::vector<material_def> rows(static_cast<std::size_t>(material_capacity) + 1);
    REQUIRE_THROWS_AS(material_catalog{rows}, std::length_error);
}

TEST_CASE(
    "a voxel is empty by its color and inert unless told otherwise", "[voxels][material]"
) {
    REQUIRE(voxel{}.is_empty());
    REQUIRE(voxel{color_ids::air, material_ids::lamp}.is_empty());
    REQUIRE_FALSE(voxel{color_ids::green[4]}.is_empty());

    const voxel plain = color_ids::green[4];
    REQUIRE(plain.material == material_ids::inert);
    REQUIRE(plain != voxel{color_ids::green[4], material_ids::leaves});
}

TEST_CASE(
    "a voxel catalog keeps color and material definitions together", "[voxels][catalog]"
) {
    const auto colors = std::array{color_def{color_id{200}, "custom.color", vw::colors::blue_10}};
    const auto materials = std::array{material_def{
        .id          = material_id{200},
        .name        = "custom.material",
        .glow        = 6,
        .light_range = 9,
        .sways       = true
    }};
    const voxel_catalog catalog{colors, materials};

    CHECK(catalog.colors.find("custom.color") == color_id{200});
    CHECK(catalog.materials.find("custom.material") == material_id{200});
    CHECK(catalog.colors.known(color_id{200}));
    CHECK(catalog.materials.known(material_id{200}));
    CHECK(catalog.colors.get(color_id{200}).value == vw::colors::blue_10);
    CHECK(catalog.materials.get(material_id{200}).glow == 6);
    CHECK(catalog.materials.emission()[200] == light_level_of(9.0F));
    CHECK(catalog.materials.swaying().test(200));
}

TEST_CASE(
    "catalogs with the same ids retain independent definitions and derived tables",
    "[voxels][catalog]"
) {
    const auto first_colors    = std::array{color_def{color_id{200}, "first", colors::blue_10}};
    const auto second_colors   = std::array{color_def{color_id{200}, "second", colors::red_6}};
    const auto first_materials = std::array{
        material_def{.id = material_id{200}, .name = "first", .light_range = 3, .sways = true}
    };
    const auto second_materials =
        std::array{material_def{.id = material_id{200}, .name = "second", .light_range = 2}};
    const voxel_catalog first{first_colors, first_materials};
    const voxel_catalog second{second_colors, second_materials};

    CHECK(first.colors.get(color_id{200}).value != second.colors.get(color_id{200}).value);
    CHECK(first.materials.emission()[200] == light_level_of(3.0F));
    CHECK(second.materials.emission()[200] == light_level_of(2.0F));
    CHECK(first.materials.swaying().test(200));
    CHECK_FALSE(second.materials.swaying().test(200));
    CHECK_FALSE(first.colors.find("second"));
    CHECK_FALSE(second.materials.find("first"));
    CHECK_FALSE(default_voxel_catalog().materials.known(material_id{200}));
}

TEST_CASE(
    "renaming a material removes the old name and refreshes its derived properties",
    "[voxels][catalog]"
) {
    const auto definitions = std::array{
        material_def{.id = material_ids::leaves, .name = "fixed.leaves", .light_range = 7},
        material_def{.id = material_id{200}, .name = "old.name", .sways = true},
        material_def{.id = material_id{200}, .name = "new.name", .light_range = 4},
    };
    const material_catalog catalog{definitions};

    CHECK_FALSE(catalog.find("leaves"));
    CHECK_FALSE(catalog.find("old.name"));
    CHECK(catalog.find("new.name") == material_id{200});
    CHECK_FALSE(catalog.swaying().test(material_ids::leaves.value));
    CHECK_FALSE(catalog.swaying().test(200));
    CHECK(catalog.emission()[material_ids::leaves.value] == light_level_of(7.0F));
    CHECK(catalog.emission()[200] == light_level_of(4.0F));
}

TEST_CASE(
    "voxel ids retain the byte storage contract", "[voxels][catalog]"
) {
    static_assert(sizeof(color_id) == 1);
    static_assert(sizeof(material_id) == 1);
    static_assert(sizeof(voxel) == 2);
    CHECK(default_voxel_catalog().colors.find("air") == color_ids::air);
    CHECK(default_voxel_catalog().materials.find("inert") == material_ids::inert);
}

TEST_CASE(
    "empty definition names are never searchable in either catalog", "[voxels][catalog]"
) {
    const auto colors    = std::array{color_def{color_id{200}, "", vw::colors::blue_10}};
    const auto materials = std::array{material_def{.id = material_id{200}}};
    const voxel_catalog catalog{colors, materials};
    CHECK(catalog.colors.known(color_id{200}));
    CHECK(catalog.materials.known(material_id{200}));
    CHECK_FALSE(catalog.colors.find(""));
    CHECK_FALSE(catalog.materials.find(""));
}

TEST_CASE(
    "definition names cannot belong to different ids in either catalog", "[voxels][catalog]"
) {
    const auto colors = std::array{
        color_def{color_id{200}, "same", vw::colors::blue_10},
        color_def{color_id{201}, "same", vw::colors::red_6}
    };
    const auto materials = std::array{
        material_def{.id = material_id{200}, .name = "same"},
        material_def{.id = material_id{201}, .name = "same"}
    };
    CHECK_THROWS_AS(color_catalog{colors}, std::invalid_argument);
    CHECK_THROWS_AS(material_catalog{materials}, std::invalid_argument);
}
