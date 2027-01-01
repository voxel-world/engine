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

constexpr game::world_settings prototype{.seed = 42, .region_radius = 2, .prototype = true};

auto parse(
    std::vector<std::string> arguments
) -> std::expected<options, std::string> {
    std::vector<char*> argv;
    for (auto& arg : arguments) {
        argv.push_back(arg.data());
    }
    return parse_options(argv);
}

auto pixel_at(
    const gfx::image_rgba& image, vec2i at
) -> color {
    const auto offset =
        (static_cast<std::size_t>(at.y) * image.width + at.x) * gfx::image_rgba::channels;
    const auto* p = image.pixels.data() + offset;
    return {p[0], p[1], p[2], p[3]};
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
          "--floor=0",
          "--floor=7",
          "--floor=-1",
          "--slice-y=4096",
          "--slice-y=-4097",
          "--layer=unknown",
          "--overlays=grid,unknown",
          "--png=",
          "--unknown=3"}) {
        CAPTURE(arg);
        CHECK_FALSE(parse({arg}));
    }
    CHECK_FALSE(parse({"--floor=2", "--slice-y=-4"}));
    CHECK_FALSE(parse({"--overlays=caves", "--floor=1"}));
    const auto floors = parse({"--floor=6"});
    REQUIRE(floors);
    CHECK(floors->request.floor == 5);
    CHECK(floors->request.structures);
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
    "atlas CLI keeps the first five layer shortcuts and accepts the region layers", "[atlas]"
) {
    constexpr std::array names{
        "regions",
        "biomes",
        "height",
        "materials",
        "vegetation",
        "cells",
        "rings",
        "difficulty",
        "neighbours"
    };
    for (std::size_t i = 0; i < names.size(); ++i) {
        CAPTURE(i);
        const auto args = parse({std::format("--layer={}", names[i]), "--png=atlas.png"});
        REQUIRE(args);
        CHECK(args->world.settings.prototype);
        CHECK(args->world.settings.region_radius == 2);
        CHECK(args->request.layer == static_cast<map_layer>(i));
        CHECK(args->request.needs_plans() == (args->request.layer == map_layer::vegetation));
    }
    const auto terrain = game::prototype_terrain();
    CHECK(overview_size(terrain, prototype) == game::region_overview_size(terrain, prototype));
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
    "atlas fits elongated outer regions without clipping or changing explicit windows", "[atlas]"
) {
    auto params                   = game::prototype_terrain();
    params.region_spacing_voxels  = 4096.0F;
    params.region_ring_density    = 5.0F;
    params.region_count_variation = 1.0F;
    params.region_jitter          = 0.45F;
    params.region_radial_jitter   = 0.45F;
    params.region_stretch         = 1.0F;
    params.region_size_variation  = 1.0F;
    params.region_bend            = 1.0F;
    params.region_warp_voxels     = 0.0F;
    params.region_merge_chance    = 0.0F;
    const auto args               = parse({"--seed=66", "--region-radius=2", "--layer=regions"});
    REQUIRE(args);
    const auto view = fit_request(*args, params);
    REQUIRE(view);
    task_executor executor{3};
    const auto map = build_map(executor, *view, params, args->world.settings);
    REQUIRE(map);
    const auto& layout = map->relief->get_regions();
    CHECK(layout.region_at(848, 14080) != content::void_region);
    CHECK(map->request.size.y / 2 > 14080);
    CHECK(map->request.size.y / 2 >= layout.extent_voxels());
    CHECK(map->request.pixels().x <= 1024);
    const auto limited = parse({"--seed=66", "--region-radius=2", "--size=28160x28160"});
    REQUIRE(limited);
    const auto crop = fit_request(*limited, params);
    REQUIRE(crop);
    CHECK_FALSE(crop->fit_regions);
    CHECK(crop->size == vec2i{28160});
    auto explicit_scale       = *view;
    explicit_scale.scale      = 7;
    explicit_scale.auto_scale = false;
    REQUIRE(explicit_scale.valid());
    const auto rejected = build_map(executor, explicit_scale, params, args->world.settings);
    REQUIRE_FALSE(rejected);
    CHECK(rejected.error().contains("--scale"));
    map_builder interactive{executor, explicit_scale, params, args->world.settings, true};
    const auto resized = interactive.finish();
    REQUIRE(resized);
    CHECK(resized->request.scale == map->request.scale);
    CHECK(resized->request.size == map->request.size);
}

TEST_CASE(
    "atlas non-divisor scale samples match the game across negative tile seams", "[atlas]"
) {
    const map_request view{
        .centre = {-512, -512}, .size = {37, 32}, .scale = 7, .layer = map_layer::materials
    };
    task_executor executor{3};
    auto settings = prototype;
    settings.region_radius.reset();
    const auto map = build_map(executor, view, game::prototype_terrain(), settings);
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
    const auto map = build_map(
        executor,
        view,
        game::prototype_terrain(),
        {.region_radius = std::nullopt, .prototype = true}
    );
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
    "atlas reuses primary and merged cells across ring, difficulty and graph layers", "[atlas]"
) {
    task_executor executor{3};
    auto terrain                    = game::prototype_terrain();
    terrain.region_merge_chance     = 1.0F;
    terrain.region_cross_ring_merge = 1.0F;
    terrain.region_merge_limit      = 3;
    map_request view{
        .size = vec2i{overview_size(terrain, prototype)}, .scale = 16, .layer = map_layer::cells
    };
    map_builder builder{executor, view, terrain, prototype, true};
    const auto cells = builder.finish();
    REQUIRE(cells);
    const auto& layout = cells->relief->get_regions();
    REQUIRE(layout.cells().size() > layout.regions().size());
    REQUIRE(cells->stats.new_pages > 0);
    CHECK(cells->stats.outer_ring == 0);
    for (const auto& cell : layout.cells()) {
        const auto pixel = view.pixel_of(cell.centre);
        REQUIRE(pixel.x > 0);
        REQUIRE(pixel.y > 0);
        REQUIRE(pixel.x + 4 < view.pixels().x);
        REQUIRE(pixel.y < view.pixels().y);
        const auto& value = cells->at(pixel);
        CHECK(value.primary == cell.id);
        CHECK(value.region == cell.owner);
        CHECK(value == sample_at(*cells->relief, view.point(pixel), view.layer));
        const auto* owner = layout.info(value.region);
        REQUIRE(owner);
        CHECK(std::ranges::contains(owner->members, value.primary));
        CHECK_FALSE(region_addresses(layout, owner->members).empty());
    }
    for (const auto layer :
         {map_layer::rings, map_layer::difficulty, map_layer::neighbours, map_layer::regions}) {
        CAPTURE(static_cast<int32>(layer));
        view.layer = layer;
        REQUIRE(builder.restart(view));
        const auto frame = builder.finish();
        REQUIRE(frame);
        CHECK(frame->samples == cells->samples);
        CHECK(frame->stats.new_pages == 0);
        CHECK(frame->stats.reused_pages == cells->stats.new_pages);
        CHECK(frame->stats.new_plans == 0);
        REQUIRE(frame->image.is_consistent());
        if (layer == map_layer::rings || layer == map_layer::difficulty) {
            REQUIRE(frame->stats.outer_ring > 0);
            for (const auto& cell : layout.cells()) {
                const auto at   = view.pixel_of(cell.centre) + vec2i{4, 0};
                const auto ring = layer == map_layer::rings ?
                    static_cast<float64>(cell.address.ring) :
                    layout.info(cell.owner)->difficulty;
                CHECK(pixel_at(frame->image, at) == ring_color(ring, frame->stats.outer_ring));
            }
        } else if (layer == map_layer::neighbours) {
            int32 linked = 0;
            for (const auto& region : layout.regions()) {
                const auto* from = layout.cell_info(region.id);
                REQUIRE(from);
                const auto a    = view.pixel_of(from->centre);
                const auto line = pixel_at(frame->image, a + vec2i{2, 0});
                CHECK(pixel_at(frame->image, a) != line);
                for (const auto neighbour : region.neighbours) {
                    if (neighbour <= region.id || !layout.info(neighbour))
                        continue;
                    const auto* to = layout.cell_info(neighbour);
                    REQUIRE(to);
                    const auto delta = view.pixel_of(to->centre) - a;
                    const auto steps = std::max(std::abs(delta.x), std::abs(delta.y));
                    REQUIRE(steps > 0);
                    const auto middle = a + delta * (steps / 2) / steps;
                    if (pixel_at(frame->image, middle) == line)
                        ++linked;
                }
            }
            CHECK(linked > 0);
        }
    }
}

TEST_CASE(
    "atlas draws no neighbour links from the isolated home to hidden rings", "[atlas]"
) {
    auto settings          = prototype;
    settings.region_radius = 0;
    const auto terrain     = game::prototype_terrain();
    const map_request view{
        .size = vec2i{overview_size(terrain, settings)}, .scale = 16, .layer = map_layer::neighbours
    };
    task_executor executor{1};
    const auto map = build_map(executor, view, terrain, settings);
    REQUIRE(map);
    const auto& layout = map->relief->get_regions();
    REQUIRE(layout.regions().size() == 1);
    REQUIRE(layout.cells().size() == 1);
    const auto& home = layout.regions().front();
    CHECK(region_addresses(layout, home.members) == "0/0");
    CHECK(region_addresses(layout, home.neighbours).empty());
    const auto image  = render_map(*map);
    const auto centre = view.pixel_of(layout.cells().front().centre);
    const auto line   = pixel_at(image, centre + vec2i{2, 0});
    int32 outside     = 0;
    for (int32 z = 0; z < view.pixels().y; ++z) {
        for (int32 x = 0; x < view.pixels().x; ++x) {
            if (std::max(std::abs(x - centre.x), std::abs(z - centre.y)) > 3 &&
                pixel_at(image, {x, z}) == line)
                ++outside;
        }
    }
    CHECK(outside == 0);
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

TEST_CASE(
    "atlas fits the canvas around the requested rectangle without stretching", "[atlas]"
) {
    const auto args = parse({"--size=1536x768", "--scale=2", "--center=-512,32"});
    REQUIRE(args);
    const auto view = fit_request(*args, game::prototype_terrain());
    REQUIRE(view);
    CHECK(view->window_raster().pixels() == vec2i{768, 384});
    CHECK(view->visible_size() == vec2i{1536, 768});

    auto window   = *view;
    window.canvas = {1600, 800};
    CHECK(window.visible_size() == view->size);
    CHECK(window.window_raster().size == view->size);
    window.canvas = {2400, 800};
    CHECK(window.visible_size() == vec2i{2304, 768});
    window.canvas = {800, 1200};
    CHECK(window.visible_size() == vec2i{1536, 2304});
    window.canvas = {};
    CHECK(window.visible_size() == view->size);
    CHECK(window.size == view->size);

    const map_request full{.canvas = {3440, 720}};
    CHECK(full.visible_size() == vec2i{156559, world_side});
    auto large      = map_request{.size = {8192, 1024}, .scale = 2, .canvas = {1600, 800}};
    const auto step = large.window_raster().scale;
    for (int32 x = -4; x <= 4; ++x) {
        large.centre.x    = x;
        const auto raster = large.window_raster();
        CHECK(raster.scale == step);
        CHECK(raster.valid());
    }
}

TEST_CASE(
    "atlas window rasters cover both edges on odd sizes and align negative origins", "[atlas]"
) {
    for (const auto canvas :
         {vec2i{2236, 1369},
          vec2i{601, 1073},
          vec2i{3440, 720},
          vec2i{7680, 3},
          vec2i{1000, 1000}}) {
        for (const auto size : {vec2i{147}, vec2i{4096}, vec2i{world_side}}) {
            for (const auto centre : {vec2i{-7, 21}, vec2i{world_side / 2 - 1, -world_side / 2}}) {
                CAPTURE(canvas.x, canvas.y, size.x, centre.x);
                const map_request view{
                    .centre = centre,
                    .size   = size,
                    .scale  = std::max(1, size.x / 1024),
                    .canvas = canvas
                };
                const auto raster  = view.window_raster();
                const auto visible = view.visible_size();
                const auto pixels  = raster.pixels();
                CHECK(raster.valid());
                CHECK(raster.centre == view.centre);
                CHECK(raster.corner().x % raster.scale == 0);
                CHECK(raster.corner().y % raster.scale == 0);
                CHECK(raster.size.x >= visible.x);
                CHECK(raster.size.y >= visible.y);
                CHECK(raster.size.x < visible.x + 2 * raster.scale);
                CHECK(raster.size.y < visible.y + 2 * raster.scale);
                CHECK(pixels.x <= limit_pixels);
                CHECK(pixels.y <= limit_pixels);
            }
        }
    }
}

TEST_CASE(
    "atlas resizes without changing the map centre or resampling cached tiles", "[atlas]"
) {
    task_executor executor{3};
    const auto terrain = game::prototype_terrain();
    map_request view{
        .size = {512, 512}, .scale = 1, .structures = true, .grid = true, .canvas = {800, 800}
    };
    map_builder builder{executor, view, terrain, prototype, true};
    const auto initial = builder.finish();
    REQUIRE(initial);
    CHECK(initial->image.width == 512);
    CHECK(initial->image.height == 512);
    view.canvas = {1600, 800};
    REQUIRE(builder.restart(view));
    const auto wide = builder.finish();
    REQUIRE(wide);
    CHECK(wide->request.centre == view.centre);
    CHECK(wide->request.size == vec2i{1024, 512});
    CHECK(wide->window_size == view.size);
    CHECK(wide->window_scale == view.scale);
    CHECK(wide->stats.reused_pages == initial->stats.new_pages);
    CHECK(wide->stats.new_pages > 0);
    const auto reference = build_map(
        executor,
        {.size = {1024, 512}, .scale = 1, .structures = true, .grid = true},
        terrain,
        prototype
    );
    REQUIRE(reference);
    CHECK(wide->image.pixels == render_map(*reference).pixels);
    view.canvas = {800, 800};
    REQUIRE(builder.restart(view));
    const auto restored = builder.finish();
    REQUIRE(restored);
    CHECK(restored->image.pixels == initial->image.pixels);
    CHECK(restored->stats.new_pages == 0);
    CHECK(restored->stats.new_plans == 0);
}

TEST_CASE(
    "atlas pans across seams and reuses terrain, plans and trees without changing pixels", "[atlas]"
) {
    task_executor executor{3};
    auto terrain = game::prototype_terrain();
    map_request view{
        .centre = {-128, 0}, .size = {512, 256}, .scale = 1, .structures = true, .statistics = true
    };
    map_builder builder{executor, view, terrain, prototype, true};
    REQUIRE_FALSE(builder.restart(view));
    auto first = builder.finish();
    REQUIRE(first);
    CHECK(first->stats.new_pages == 8);
    CHECK(first->stats.new_plans > 0);
    const auto check_frame = [&] {
        REQUIRE(builder.restart(view));
        auto frame = builder.finish();
        REQUIRE(frame);
        const auto reference = build_map(executor, view, terrain, prototype);
        REQUIRE(reference);
        CHECK(frame->image.pixels == render_map(*reference).pixels);
        CHECK(frame->objects == reference->objects);
        CHECK(frame->trees == reference->trees);
        CHECK(frame->stats.biomes == reference->stats.biomes);
        CHECK(frame->stats.rejected == reference->stats.rejected);
        return frame->stats;
    };
    view.centre.x += 32;
    auto shifted = check_frame();
    CHECK(shifted.new_pages == 2);
    CHECK(shifted.reused_pages == 8);
    CHECK(shifted.new_plans == 0);
    view.grid  = true;
    view.floor = 0;
    CHECK(check_frame().new_pages == 0);
    view.floor = 1;
    CHECK(check_frame().new_pages == 0);
    view.floor.reset();
    view.layer = map_layer::vegetation;
    CHECK(check_frame().new_pages == 10);
    view.centre.x -= 32;
    CHECK(check_frame().new_pages == 0);
    view.layer  = map_layer::height;
    view.scale  = 3;
    view.size   = {901, 673};
    view.centre = {-512, -512};
    CHECK(check_frame().new_pages > 0);
    view.centre = view.centre + vec2i{9, -9};
    CHECK(check_frame().reused_pages > 0);
    ++view.centre.x;
    CHECK(check_frame().new_pages > 0);
    REQUIRE(builder.restart(view));
    builder.cancel();
    REQUIRE_FALSE(builder.finish());
    CHECK(check_frame().new_plans == 0);
}

TEST_CASE(
    "atlas relative floors respect independent elevations and hide absent floors", "[atlas]"
) {
    const auto west = game::pack_dungeon({-90, 40, 0}, 42, {.floors = 2, .descent = 20});
    const auto east = game::pack_dungeon({90, 12, 0}, 65, {.floors = 4, .descent = 13});
    const auto a    = game::unpack_dungeon(west);
    const auto b    = game::unpack_dungeon(east);
    REQUIRE(a);
    REQUIRE(b);
    CHECK(a->floor_y(1) != b->floor_y(1));
    map_snapshot map{
        .request = {.size = {320, 176}, .scale = 1, .structures = true, .floor = 1},
        .relief  = std::make_shared<const game::relief_noise>(game::prototype_terrain(), prototype),
        .objects = {west, east}
    };
    map.samples.resize(320 * 176);
    const auto marked = [&](const gfx::image_rgba& image, vec3i at) {
        const auto pixel  = map.request.pixel_of({at.x, at.z});
        const auto* start = image.pixels.data();
        return !std::equal(start, start + 4, start + 4 * (pixel.y * 320 + pixel.x));
    };
    auto image = render_map(map);
    CHECK(marked(image, a->heart));
    for (const auto& room : b->rooms)
        if (room.floor == 1)
            CHECK(marked(image, room.centre()));
    map.request.floor = 3;
    image             = render_map(map);
    CHECK_FALSE(marked(image, a->heart));
    CHECK(marked(image, b->heart));
    map.request.parts = {
        .rooms = false, .passages = false, .stairs = false, .treasure = false, .heart = false
    };
    auto blank = render_map(map);
    CHECK_FALSE(marked(blank, b->heart));
    map.request.parts.heart = true;
    CHECK(marked(render_map(map), b->heart));
    map.request.parts.heart  = false;
    map.request.parts.stairs = true;
    CHECK(marked(render_map(map), b->stairs.back().bottom + vec3i{0, 0, 2}));
}
