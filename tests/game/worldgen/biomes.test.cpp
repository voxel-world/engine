#include <catch2/catch_test_macros.hpp>

import std;
import vw.core;
import vw.world.content;
import vw.world;
import vw.game.worldgen;

using namespace vw;
using namespace vw::game;

TEST_CASE(
    "the atlas climate grid has nine distinct profiles with layered terrain materials",
    "[world][biomes]"
) {
    const auto profiles = prototype_biomes();
    constexpr std::array names{
        "desert", "plains", "marsh", "steppe", "hills", "forest", "badlands", "mountains", "alpine"
    };
    constexpr std::array tops{
        material_ids::sand,
        material_ids::grass,
        material_ids::peat,
        material_ids::dry_grass,
        material_ids::grass,
        material_ids::grass,
        material_ids::clay,
        material_ids::gravel,
        material_ids::snow
    };
    constexpr std::array soils{
        material_ids::sandstone,
        material_ids::dirt,
        material_ids::clay,
        material_ids::dirt,
        material_ids::dirt,
        material_ids::dirt,
        material_ids::sandstone,
        material_ids::stone,
        material_ids::ice
    };
    REQUIRE(profiles.size() == names.size());
    const perlin_noise noise{42};
    for (std::size_t i = 0; i < profiles.size(); ++i) {
        const auto& biome = profiles[i];
        CAPTURE(i);
        CHECK(biome_name(biome) == names[i]);
        const auto& climate = climate_of(biome);
        if (i % 3 != 0) {
            CHECK(climate.relief == climate_of(profiles[i - 1]).relief);
            CHECK(climate.moisture > climate_of(profiles[i - 1]).moisture);
        }
        if (i >= 3) {
            CHECK(climate.relief > climate_of(profiles[i - 3]).relief);
            CHECK(climate.moisture == climate_of(profiles[i - 3]).moisture);
        }
        const auto paint = paint_of(biome, {.noise = &noise, .x = -19, .z = 17});
        REQUIRE(paint.count >= 2);
        CHECK(paint.layers[0].fill.material == tops[i]);
        CHECK(paint.layers[1].fill.material == soils[i]);
        CHECK_FALSE(paint.layers[0].fill.is_empty());
        const auto steep = paint_of(biome, {.noise = &noise, .slope = 4.0F});
        REQUIRE(steep.count == 1);
        CHECK_FALSE(steep.fertile);
        CHECK(steep.cover == 0);
    }
    CHECK(woods_of(profiles[5]).density > woods_of(profiles[4]).density);
    CHECK(woods_of(profiles[4]).density > woods_of(profiles[1]).density);
}

TEST_CASE(
    "the prototype world contains all nine biomes on the starter seed", "[world][biomes]"
) {
    terrain_params params;
    params.region_spacing_voxels = 640.0F;
    params.biome_blend           = 0.12F;
    params.tone_blend            = 0.15F;
    params.biomes                = prototype_biomes();
    const relief_noise relief{
        params, world_settings{.seed = 42, .region_radius = 1, .prototype = true}
    };
    std::array<uint32, 9> counts{};
    for (int32 z = -960; z < 960; z += 24) {
        for (int32 x = -960; x < 960; x += 24) {
            const auto shape = relief.shape_at(x, z);
            if (!shape.is_void()) {
                REQUIRE(shape.biome < counts.size());
                ++counts[shape.biome];
            }
        }
    }
    for (std::size_t i = 0; i < counts.size(); ++i) {
        CAPTURE(i);
        CHECK(counts[i] > 0);
    }
}

TEST_CASE(
    "atlas settings reset and round trip each biome against its own defaults",
    "[world][settings][biomes]"
) {
    const auto base     = prototype_terrain();
    const auto& catalog = default_voxel_catalog();
    const auto changed  = parse_terrain_settings(
        R"({"world":{"region_spacing_voxels":1000,"region_jitter":0.45,"landscape_frequency":0.01,"region_warp_frequency":0.0005,"biome_blend":0.15,"tone_blend":0.3,"region_warp_voxels":60},"biomes":{"alpine":{"height":11,"surface":{"material":"inert"}},"marsh":{"dirt_depth":7},"plains":{"grass":{"material":"clay"}}}})",
        catalog,
        base
    );
    REQUIRE(changed);
    const auto text = dump_terrain_settings(*changed, catalog);
    CHECK_FALSE(text.contains("hills"));
    CHECK_FALSE(text.contains("desert"));
    const auto restored = parse_terrain_settings(text, catalog, base);
    REQUIRE(restored);
    CHECK(dump_terrain_settings(*restored, catalog) == text);
    CHECK(restored->region_spacing_voxels == 1000.0F);
    CHECK(restored->region_jitter == 0.45F);
    CHECK(restored->landscape_frequency == 0.01F);
    CHECK(restored->region_warp_frequency == 0.0005F);
    CHECK(restored->region_warp_voxels == 60.0F);
    CHECK(restored->biome_blend == 0.15F);
    CHECK(restored->tone_blend == 0.3F);
    CHECK_FALSE(
        parse_terrain_settings(R"({"biomes":{"marsh":{"dirt_depth":1e30}}})", catalog, base)
    );
    CHECK(std::get<landform_biome>(restored->biomes[1]).surface.material == material_ids::clay);
    CHECK(std::get<landform_biome>(restored->biomes[2]).dirt_depth == 7);
    const auto& alpine = restored->biomes.back();
    CHECK(std::get<landform_biome>(alpine).surface.material == material_ids::inert);
    CHECK(std::get<landform_biome>(alpine).height == 11.0F);
    CHECK(std::get<landform_biome>(stock_biome(alpine)).surface.material == material_ids::snow);
}

TEST_CASE(
    "atlas generation controls round trip and reject invalid ranges", "[world][settings][biomes]"
) {
    const auto& catalog = default_voxel_catalog();
    const auto base     = prototype_terrain();
    const auto custom   = parse_terrain_settings(
        R"({"world":{
        "region_ring_density":6.75,"region_count_variation":0.25,
        "region_radial_jitter":0.12,"region_size_variation":1,"region_bend":0.5,
        "region_merge_chance":0.9,"region_cross_ring_merge":0.3,"region_merge_limit":2,
        "region_stretch":0.1,"height_scale":2,"grass_density":0,"tree_density":1.5,
        "cave_density":0.1,"cave_depth_chunks":7,"cave_branching":1,
        "dungeons_min":2,"dungeons_max":2,"dungeon_floors":6,"dungeon_rooms":14,
        "dungeon_branching":1,"ruins_density":0,"graveyard_density":1
    }})",
        catalog,
        base
    );
    REQUIRE(custom);
    const auto text = dump_terrain_settings(*custom, catalog);
    CHECK_FALSE(text.contains("seed"));
    CHECK_FALSE(text.contains("region_radius"));
    const auto restored = parse_terrain_settings(text, catalog, base);
    REQUIRE(restored);
    CHECK(dump_terrain_settings(*restored, catalog) == text);
    CHECK(restored->region_ring_density == 6.75F);
    CHECK(restored->region_count_variation == 0.25F);
    CHECK(restored->region_radial_jitter == 0.12F);
    CHECK(restored->region_size_variation == 1.0F);
    CHECK(restored->region_bend == 0.5F);
    CHECK(restored->region_merge_chance == 0.9F);
    CHECK(restored->region_cross_ring_merge == 0.3F);
    CHECK(restored->region_merge_limit == 2);
    CHECK(restored->dungeon_floors == 6);
    CHECK(restored->dungeon_rooms == 14);
    CHECK(restored->dungeon_depth_chunks == 7);
    CHECK(restored->dungeons_min == 2);
    CHECK(restored->dungeons_max == 2);
    CHECK(restored->grass_density == 0.0F);
    const world_settings settings{.region_radius = 1, .prototype = true};
    const relief_noise stock{base, settings};
    const relief_noise scaled{*restored, settings};
    CHECK(scaled.shape_at(37, 18).height == stock.shape_at(37, 18).height * 2.0);
    const perlin_noise noise{42};
    bool found = false;
    for (int32 z = 0; z < 80; ++z) {
        column_facts facts{.noise = &noise, .x = 8, .z = static_cast<float64>(z)};
        found |= paint_of(base.biomes[1], facts).cover != 0;
        facts.grass_density = 0.0F;
        CHECK(paint_of(base.biomes[1], facts).cover == 0);
    }
    CHECK(found);
    CHECK(
        parse_terrain_settings(R"({"world":{"dungeon_floors":0,"dungeon_rooms":0}})", catalog, base)
    );
    for (const auto* rule :
         {R"("dungeons_min":3,"dungeons_max":2)",
          R"("dungeon_floors":1)",
          R"("dungeon_rooms":7)",
          R"("dungeon_floors":3.5)",
          R"("seed":42)",
          R"("region_radius":2)",
          R"("region_ring_density":0)",
          R"("region_radial_jitter":0.46)",
          R"("region_merge_chance":1.1)",
          R"("region_merge_limit":0)",
          R"("region_merge_limit":4)",
          R"("region_merge_limit":2.5)",
          R"("tree_density":2.1)",
          R"("height_scale":0)",
          R"("cave_depth_chunks":0)"}) {
        CAPTURE(rule);
        CHECK_FALSE(
            parse_terrain_settings(std::format(R"({{"world":{{{}}}}})", rule), catalog, base)
        );
    }
}
