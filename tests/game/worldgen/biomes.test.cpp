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
