import std;
import vw.core;
import vw.game.worldgen;
import vw.game.world_options;
import vw.atlas;
#ifdef VW_ATLAS_WINDOW
import vw.atlas.window;
#endif

namespace {

using namespace vw;

auto snapshot(
    const atlas::options& args
) -> std::expected<void, std::string> {
    auto params = atlas::read_settings(args.world);
    if (!params)
        return std::unexpected(params.error());
    auto view = atlas::fit_request(args, *params);
    if (!view)
        return std::unexpected(view.error());

    task_executor executor;
    const auto start = std::chrono::steady_clock::now();
    auto map         = atlas::build_map(executor, *view, std::move(*params), args.world.settings);
    if (!map)
        return std::unexpected(map.error());
    *view              = map->request;
    const auto image   = atlas::render_map(*map);
    const auto& layout = map->relief->get_regions();
    const auto elapsed =
        std::chrono::duration<float64, std::milli>(std::chrono::steady_clock::now() - start)
            .count();
    if (const auto saved = atlas::save_map(args.png, image); !saved)
        return saved;
    std::println(
        "seed={} size={}x{} scale={} pixels={}x{} build_ms={:.3f} png={}",
        args.world.settings.seed,
        view->size.x,
        view->size.y,
        view->scale,
        image.width,
        image.height,
        elapsed,
        args.png.string()
    );
    for (const auto point : args.probes) {
        const auto value = atlas::sample_at(*map->relief, point, view->layer);
        const auto biome = value.region == 0 ?
            std::string_view{"void"} :
            game::biome_name(map->relief->biomes()[value.biome]);
        std::println(
            "map-probe x={} z={} region={} biome={}", point.x, point.y, value.region, biome
        );
        if (!view->statistics &&
            (view->layer == atlas::map_layer::biomes || view->layer == atlas::map_layer::height ||
             view->layer == atlas::map_layer::materials))
            continue;
        const auto* cell   = layout.cell_info(value.primary);
        const auto* region = layout.info(value.region);
        if (cell && region)
            std::println(
                "region-probe x={} z={} cell={} address={}/{} center={},{} cell_area={} "
                "region={} region_address={}/{} region_area={} difficulty={:.4f} "
                "members=[{}] neighbours=[{}]",
                point.x,
                point.y,
                cell->id,
                cell->address.ring,
                cell->address.sector,
                cell->centre.x,
                cell->centre.y,
                cell->area,
                region->id,
                region->address.ring,
                region->address.sector,
                region->area,
                region->difficulty,
                atlas::region_addresses(layout, region->members),
                atlas::region_addresses(layout, region->neighbours)
            );
    }
    if (view->statistics) {
        const auto& stats = map->stats;
        std::println(
            "layout_cells={} layout_regions={} outer_ring={}",
            layout.cells().size(),
            layout.regions().size(),
            stats.outer_ring
        );
        std::println(
            "land_samples={} area_tiles={:.4f} overlaps_xz={} intersections_xyz={} rejected={}",
            stats.land,
            stats.area_tiles,
            stats.overlaps,
            stats.intersections,
            stats.rejected
        );
        for (std::size_t i = 0; i < stats.biomes.size(); ++i)
            std::println(
                "biome={} samples={}", game::biome_name(map->relief->biomes()[i]), stats.biomes[i]
            );
        for (const auto& [kind, count] : stats.counts)
            std::println(
                "object={} count={} per_tile={:.4f}", kind, count, count / stats.area_tiles
            );
        for (const auto& info : map->dungeons) {
            std::println(
                "dungeon entrance={},{},{} heart={},{},{} floors={} rooms={} center={},{} "
                "size={}x{}",
                info.entrance.x,
                info.entrance.y,
                info.entrance.z,
                info.heart.x,
                info.heart.y,
                info.heart.z,
                info.floors,
                std::accumulate(info.rooms.begin(), info.rooms.end(), 0),
                info.centre.x,
                info.centre.y,
                info.side,
                info.side
            );
        }
    }
    return {};
}

auto run(
    std::span<char*> arguments
) -> std::expected<void, std::string> {
    if (std::ranges::contains(arguments, std::string_view{"--help"})) {
        std::println(
            R"(atlas [--png=FILE] [--settings=FILE] [--seed=N] [--region-radius=all|N]
      [--layer=regions|biomes|height|materials|vegetation|cells|rings|difficulty|neighbours]
      [--overlays=structures,caves,grid,start] [--floor=1..6 | --slice-y=Y]
      [--center=X,Z] [--size=WIDTHxHEIGHT] [--scale=VOXELS_PER_PIXEL]
      [--probe=X,Z ...] [--stats]
Coordinates and extents are in voxels. Default ring radius 2. Use --region-radius=all for 64x64 tiles.
Region probes show ring/sector addresses and areas in 16x16 raster cells.)"
        );
        return {};
    }
    auto args = atlas::parse_options(arguments);
    if (!args)
        return std::unexpected(args.error());
    if (!args->png.empty())
        return snapshot(*args);
#ifdef VW_ATLAS_WINDOW
    return atlas::run_window(*args);
#else
    return std::unexpected("Headless Atlas requires --png=FILE");
#endif
}
}  // namespace

auto main(
    int argc, char** argv
) -> int {
    try {
        if (auto result = run({argv + 1, static_cast<std::size_t>(argc - 1)}); !result) {
            std::println(std::cerr, "atlas: {}", result.error());
            return 1;
        }
        return 0;
    } catch (const std::exception& e) {
        std::println(std::cerr, "atlas: {}", e.what());
        return 1;
    }
}
