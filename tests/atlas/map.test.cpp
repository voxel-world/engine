#include <catch2/catch_test_macros.hpp>

import std;
import vw.core;
import vw.world.content;
import vw.world;
import vw.game.worldgen;
import vw.game.world_options;
import vw.gfx.image;
import vw.atlas;

using namespace vw;
using namespace vw::atlas;

namespace {

constexpr game::world_settings prototype{.seed = 42, .region_radius = 1, .prototype = true};

auto parse(
    std::vector<std::string> arguments
) -> std::expected<options, std::string> {
    std::vector<char*> argv;
    for (auto& arg : arguments) {
        argv.push_back(arg.data());
    }
    return parse_options(argv);
}

}  // namespace

TEST_CASE(
    "atlas CLI validates numeric limits and rejects malformed options", "[atlas]"
) {
    for (const auto* arg :
         {"--seed=-1",
          "--seed=4294967296",
          "--region-radius=128",
          "--size=8,7",
          "--size=1x0",
          "--size=32769x1",
          "--scale=0",
          "--scale=-1",
          "--scale=3x",
          "--center=-16385,0",
          "--probe=0,16384",
          "--slice-y=4096",
          "--slice-y=-4097",
          "--layer=unknown",
          "--overlays=grid,unknown",
          "--png=",
          "--unknown=3"}) {
        CAPTURE(arg);
        CHECK_FALSE(parse({arg}));
    }
    const auto args = parse(
        {"--seed=4294967295",
         "--region-radius=all",
         "--center=-16384,16383",
         "--layer=height",
         "--slice-y=-4096",
         "--probe=0,0",
         "--probe=1,-1",
         "--stats"}
    );
    REQUIRE(args);
    CHECK(args->world.settings.seed == std::numeric_limits<uint32>::max());
    CHECK_FALSE(args->world.settings.region_radius);
    CHECK(args->request.centre == vec2i{-16384, 16383});
    CHECK(args->request.layer == map_layer::height);
    CHECK(args->request.slice_y == -4096);
    CHECK(args->request.structures);
    CHECK(args->request.caves);
    CHECK(args->request.statistics);
    CHECK(args->probes == std::vector<vec2i>{{0, 0}, {1, -1}});
}

TEST_CASE(
    "atlas CLI preserves explicit scale and bounds the output resolution", "[atlas]"
) {
    const auto terrain = game::prototype_terrain();
    const auto args    = parse({"--scale=7", "--size=37x32", "--center=-512,-512"});
    REQUIRE(args);
    const auto view = fit_request(*args, terrain);
    REQUIRE(view);
    CHECK(view->scale == 7);
    CHECK(view->pixels() == vec2i{6, 5});
    CHECK(view->corner() == vec2i{-530, -528});
    CHECK(view->point({5, 4}) == vec2i{-495, -500});
    CHECK(view->pixel_of({-531, -536}) == vec2i{-1, -2});

    const auto full = parse({"--region-radius=all"});
    REQUIRE(full);
    const auto overview = fit_request(*full, terrain);
    REQUIRE(overview);
    CHECK(overview->size == vec2i{world_side, world_side});
    CHECK(overview->pixels() == vec2i{1024, 1024});
    const auto too_large = parse({"--region-radius=all", "--scale=7"});
    REQUIRE(too_large);
    CHECK_FALSE(fit_request(*too_large, terrain));
}

TEST_CASE(
    "atlas non-divisor scale samples match the game across negative tile seams", "[atlas]"
) {
    const map_request view{
        .centre = {-512, -512}, .size = {37, 32}, .scale = 7, .layer = map_layer::materials
    };
    task_executor executor{3};
    const auto map = build_map(executor, view, game::prototype_terrain(), prototype);
    REQUIRE(map);
    const auto levels = game::overworld_levels(map->relief);
    REQUIRE(map->stats.land == 30);
    for (int32 z = 0; z < 5; ++z) {
        for (int32 x = 0; x < 6; ++x) {
            CAPTURE(x, z);
            const vec2i point{-530 + x * 7, -528 + z * 7};
            const vec2i tile{x < 3 ? -2 : -1, z < 3 ? -2 : -1};
            const auto local  = point - tile * content::tile_side_voxels;
            const auto cell   = local / content::region_cell_voxels;
            const auto raster = levels.layout->raster_of(tile);
            const auto& value = map->at({x, z});
            CHECK(value == sample_at(*map->relief, point, view.layer));
            CHECK(value.region == raster.at(cell.x, cell.y));
            CHECK(value.height == map->relief->surface_height_at(point.x, point.y));
            CHECK(value.surface.color == map->relief->surface_color_at(point.x, point.y));
        }
    }
}

TEST_CASE(
    "atlas clips coverage at the world border and respects the region radius", "[atlas]"
) {
    const vec2i edge{-world_side / 2, world_side / 2 - 1};
    const map_request view{.centre = edge, .size = {5, 5}, .scale = 1};
    task_executor executor{1};
    const auto map =
        build_map(executor, view, game::prototype_terrain(), {.region_radius = std::nullopt});
    REQUIRE(map);
    CHECK(map->stats.land == 9);
    CHECK(map->stats.area_tiles == 9.0 / (content::tile_side_voxels * content::tile_side_voxels));
    CHECK(map->at({2, 2}).region != content::void_region);
    CHECK(map->at({1, 2}).region == content::void_region);
    CHECK(map->at({2, 3}).region == content::void_region);
    CHECK(sample_at(*map->relief, edge + vec2i{-1, 0}, view.layer).region == content::void_region);
    CHECK(sample_at(*map->relief, edge + vec2i{0, 1}, view.layer).region == content::void_region);
    const game::relief_noise limited{game::prototype_terrain(), prototype};
    CHECK(sample_at(limited, edge, view.layer).region == content::void_region);
    CHECK(sample_at(limited, {}, view.layer).region != content::void_region);
}

TEST_CASE(
    "atlas workers produce identical plans, samples and PNG pixels", "[atlas]"
) {
    const map_request view{
        .size       = {251, 137},
        .scale      = 5,
        .layer      = map_layer::vegetation,
        .structures = true,
        .statistics = true
    };
    auto terrain  = game::prototype_terrain();
    terrain.caves = false;
    task_executor serial{1};
    task_executor parallel{3};
    const auto one  = build_map(serial, view, terrain, prototype);
    const auto many = build_map(parallel, view, terrain, prototype);
    REQUIRE(one);
    REQUIRE(many);
    CHECK_FALSE(one->objects.empty());
    CHECK(one->samples == many->samples);
    CHECK(one->objects == many->objects);
    CHECK(one->trees == many->trees);
    CHECK(one->stats.biomes == many->stats.biomes);
    CHECK(one->stats.rejected == many->stats.rejected);
    const auto image = render_map(*one);
    REQUIRE(image.is_consistent());
    CHECK(image.width == 51);
    CHECK(image.height == 28);
    const auto bytes = gfx::encode_png(image);
    REQUIRE(bytes);
    const auto again = gfx::encode_png(render_map(*many));
    REQUIRE(again);
    CHECK(*bytes == *again);
    const auto decoded = gfx::decode_png(*bytes);
    REQUIRE(decoded);
    CHECK(decoded->width == image.width);
    CHECK(decoded->height == image.height);
    CHECK(decoded->pixels == image.pixels);
}

TEST_CASE(
    "atlas counts inclusive XZ overlaps and XYZ intersections once per pair", "[atlas]"
) {
    const std::array<content::placed_object, 4> objects{
        {{.kind = "site", .bounds = {{0, 0, 0}, {3, 3, 3}}},
         {.kind = "site", .bounds = {{-3, -3, -3}, {0, 0, 0}}},
         {.kind = "tunnel", .bounds = {{1, -2, 1}, {2, -1, 2}}},
         {.kind = "site", .bounds = {{0, 0, 4}, {3, 3, 5}}}}
    };
    map_statistics stats;
    measure_objects(objects, stats);
    CHECK(stats.counts.at("site") == 3);
    CHECK(stats.counts.at("tunnel") == 1);
    CHECK(stats.overlaps == 2);
    CHECK(stats.intersections == 1);
    measure_objects({}, stats);
    CHECK(stats.counts.empty());
    CHECK(stats.overlaps == 0);
    CHECK(stats.intersections == 0);
}

TEST_CASE(
    "atlas underground slice shows only rooms and passages at the selected Y", "[atlas]"
) {
    const content::placed_object dungeon{
        .kind   = std::string{game::dungeon_object},
        .seed   = 42,
        .bounds = game::dungeon_bounds({0, 21, 0})
    };
    const auto layout = game::unpack_dungeon(dungeon);
    REQUIRE(layout);
    const auto extent = dungeon.bounds.high - dungeon.bounds.low + vec3i{1};
    map_snapshot map{
        .request = {.size = {extent.x, extent.z}, .scale = 1, .structures = true},
        .relief  = std::make_shared<const game::relief_noise>(game::prototype_terrain(), prototype),
        .objects = {dungeon}
    };
    map.samples.resize(static_cast<std::size_t>(extent.x * extent.z));
    for (const int32 y :
         {layout->heart.y,
          layout->heart.y + game::dungeon_layout::floor_drop,
          layout->entrance.y,
          dungeon.bounds.low.y - 1}) {
        CAPTURE(y);
        map.request.slice_y = y;
        const auto image    = render_map(map);
        REQUIRE(image.is_consistent());
        REQUIRE(image.width == static_cast<uint32>(extent.x));
        REQUIRE(image.height == static_cast<uint32>(extent.z));
        const auto* background = image.pixels.data();
        for (int32 z = 0; z < extent.z; ++z) {
            for (int32 x = 0; x < extent.x; ++x) {
                const vec3i at{dungeon.bounds.low.x + x, y, dungeon.bounds.low.z + z};
                const auto contains = [at](const content::plan_box& box) {
                    return box.meets(at, at);
                };
                const bool occupied = std::ranges::any_of(layout->passages, contains) ||
                    std::ranges::any_of(layout->rooms, contains, &game::dungeon_room::bounds);
                const auto* pixel = background + (z * extent.x + x) * gfx::image_rgba::channels;
                const bool marked =
                    !std::equal(pixel, pixel + gfx::image_rgba::channels, background);
                REQUIRE(marked == occupied);
            }
        }
    }
}

TEST_CASE(
    "atlas drops obsolete work and reuses the same executor", "[atlas]"
) {
    task_executor executor{1};
    map_request view{.size = {512, 512}, .scale = 8, .layer = map_layer::vegetation};
    map_builder pending{executor, view, game::prototype_terrain(), prototype};
    pending.cancel();
    REQUIRE_FALSE(pending.finish());
    view.layer      = map_layer::biomes;
    const auto next = build_map(executor, view, game::prototype_terrain(), prototype);
    REQUIRE(next);
    CHECK(next->stats.land > 0);
}
