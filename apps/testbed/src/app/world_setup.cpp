module vw.testbed;

import std;
import vw.core;
import vw.world.content;
import vw.world;
import vw.game.worldgen;
import vw.game.world_options;
import vw.gfx.window;
import vw.gfx;

namespace vw::testbed {

auto testbed_app::setup_world_grid(
    game::terrain_params params
) -> void {
    auto& world = get_engine().get_world();

    install_terrain_(std::move(params));

    viewer_ =
        world.create()
            .with<ecs::transform_component>()
            .with<ecs::world_view_component>()
            .get_entity();
}

auto testbed_app::pin_viewer(
    int32 radius, std::optional<vec3f> center, float32 reach
) -> void {
    viewer_anchor_ = viewer_anchor{center, radius, reach};
    apply_view_reach_();
}

auto testbed_app::apply_view_reach_() -> void {
    if (viewer_anchor_.radius > 0) {
        shells_.near.radius    = std::max(shells_.near.radius, viewer_anchor_.radius);
        shells_.visible.radius = std::max(shells_.visible.radius, shells_.near.radius);
    }
    view_distance_ = static_cast<uint32>(shells_.visible.radius);
    auto& world    = get_engine().get_world();
    if (world.registry().alive(viewer_)) {
        world.edit<ecs::world_view_component>(viewer_).shells = shells_;
    }
    auto& renderer           = get_engine().get_renderer();
    const float32 draw_reach = static_cast<float32>(shells_.visible.radius) *
        static_cast<float32>(ecs::chunk::size) *
        static_cast<float32>(generator_params_.world_units_per_voxel);
    auto& fog         = renderer.get_fog_settings();
    fog.near_distance = gfx::preset_of(quality_).fog_near_share * draw_reach;
    fog.far_distance  = gfx::fog_far_share * draw_reach;
    if (viewer_anchor_.radius > 0) {
        fog.near_distance = std::max(fog.near_distance, viewer_anchor_.reach);
        fog.far_distance  = std::max(fog.far_distance, viewer_anchor_.reach * 1.1F);
    }
    get_engine().get_camera().set_far(fog.far_distance);
}

// см. docs/architecture/rendering.md#пресеты-качества
auto testbed_app::apply_quality_(
    gfx::quality_tier tier
) -> void {
    const auto& preset = gfx::preset_of(tier);
    quality_           = tier;
    shells_            = preset.shells;
    auto& renderer     = get_engine().get_renderer();
    renderer.set_render_scale(preset.render_scale);
    renderer.get_grass_settings().radius_columns = preset.grass_radius_columns;
    renderer.get_bloom_settings().enabled        = preset.bloom;
    renderer.get_ray_settings().shadow_distance  = preset.shadow_distance;
    if (store_) {
        store_->set_cache_tiles(preset.store_cache_tiles);
    }
    apply_view_reach_();
    auto& world   = get_engine().get_world();
    lod_distance_ = gfx::lod_base_chunks_behind_fog(view_distance_);
    world.system<gfx::lod_system>().set_default_base_distance(
        lod_distance_ * static_cast<float32>(ecs::chunk::size * world_units_per_voxel())
    );
}

auto testbed_app::rebuild_terrain(
    game::terrain_params params
) -> void {
    install_terrain_(std::move(params));
}

auto testbed_app::probe_map() const -> std::expected<bool, std::string> {
    namespace storage = ::vw::content;
    constexpr std::array positions{
        std::array{vec2i{0, 0}, vec2i{144, 224}, vec2i{480, 480}},
        std::array{vec2i{-1, 0}, vec2i{-192, 352}, vec2i{-496, 464}},
        std::array{vec2i{0, -1}, vec2i{368, -128}, vec2i{464, -480}},
        std::array{vec2i{-1, -1}, vec2i{-224, -240}, vec2i{-480, -496}}
    };
    const auto column = [](vec2i point) -> vec2i {
        return {
            storage::tile_floor_div(point.x, storage::stored_chunk_side),
            storage::tile_floor_div(point.y, storage::stored_chunk_side)
        };
    };
    for (const auto& points : positions) {
        if (!grid().has_column(column(points.front()))) {
            return false;
        }
    }

    const auto& relief = reference_terrain_->relief();
    for (const auto& points : positions) {
        const auto tile  = storage::tile_of_column(column(points.front()));
        const auto index = store_->load_index(tile);
        if (!index) {
            return std::unexpected(
                std::format(
                    "map-probe tile {},{}: {}", tile.x, tile.y, storage::describe(index.error())
                )
            );
        }
        if (!*index || !(*index)->regions) {
            return std::unexpected(std::format("map-probe tile {},{} has no REGN", tile.x, tile.y));
        }
        for (const vec2i point : points) {
            const vec2i local = point - tile * storage::tile_side_voxels;
            const auto id     = (*index)->regions->at(
                local.x / storage::region_cell_voxels, local.y / storage::region_cell_voxels
            );
            const auto biome = id == storage::void_region ?
                std::string_view{"void"} :
                game::biome_name(relief.biome_at(point.x, point.y));
            log::info("map-probe x={} z={} region={} biome={}", point.x, point.y, id, biome);
        }
    }
    return true;
}

auto testbed_app::install_terrain_(
    game::terrain_params params
) -> void {
    auto& world = get_engine().get_world();

    generator_params_ = std::move(params);
    const auto relief =
        std::make_shared<const game::relief_noise>(generator_params_, options_.settings);
    reference_terrain_ = std::make_unique<const game::overworld_tile_builder>(relief);
    const int32 units  = generator_params_.world_units_per_voxel;

    auto& gs = world.system<ecs::world_grid_system>();
    gs.set_grid(nullptr);
    store_ = open_store_();

    ecs::generation_levels levels;
    if (!no_generator_) {
        levels = game::overworld_levels(relief);
        if (landmarks_) {
            add_testbed_landmarks(levels, relief);
        }
    }
    store_->set_cache_tiles(gfx::preset_of(quality_).store_cache_tiles);
    auto tiles =
        std::make_unique<ecs::generation_queue>(store_, std::move(levels), *executor_, units);
    auto grid   = std::make_unique<ecs::world_grid>(world, units);
    world_grid_ = grid.get();
    gs.set_grid(std::move(grid));
    gs.set_generator(std::move(tiles));
    auto writer = std::make_unique<ecs::checkpoint_writer>(store_, *executor_);
    writer->set_interval(checkpoint_seconds_);
    gs.set_saver(std::move(writer));

    const auto chunk_units =
        static_cast<float32>(ecs::chunk::size * generator_params_.world_units_per_voxel);

    auto& lod = world.system<gfx::lod_system>();
    lod.set_default_base_distance(lod_distance_ * chunk_units);
    lod.set_forced_level(lod_level_);
}

// см. docs/architecture/world.md#хранилище-мира
auto testbed_app::open_store_() -> std::shared_ptr<::vw::content::world_store> {
    namespace storage   = ::vw::content;
    const auto catalogs = storage::catalog_versions::engine_defaults();
    const storage::world_manifest manifest{
        .format = storage::tile_format_current, .generator = "perlin", .generator_settings = {}
    };
    if (!world_dir_) {
        storage_note_ = "world in memory";
        return storage::world_store::in_memory(manifest, catalogs);
    }
    std::error_code probe;
    const bool exists = std::filesystem::exists(*world_dir_ / "world.json", probe);
    auto opened       = exists ?
              storage::world_store::open_on_disk(*world_dir_, catalogs) :
              storage::world_store::create_on_disk(*world_dir_, manifest, catalogs);
    if (!opened) {
        storage_note_ = std::format(
            "world {} refused: {}, kept in memory",
            world_dir_->string(),
            storage::describe(opened.error())
        );
        log::error("{}", storage_note_);
        return storage::world_store::in_memory(manifest, catalogs);
    }
    storage_note_ = std::format("world {} {}", exists ? "opened" : "created", world_dir_->string());
    log::info("{}", storage_note_);
    return std::move(*opened);
}

auto testbed_app::try_place_camera() -> void {
    if (camera_placed_) {
        return;
    }

    for (auto column : {vec2i{0, 0}, vec2i{-1, 0}, vec2i{0, -1}, vec2i{-1, -1}}) {
        if (world_grid_->tops_of(column) == nullptr) {
            return;
        }
    }

    constexpr int32 probe_radius = 48;
    constexpr int32 probe_step   = 4;
    constexpr int32 eye_height   = 6;

    std::optional<int32> highest;
    for (int32 x = -probe_radius; x <= probe_radius; x += probe_step) {
        for (int32 z = -probe_radius; z <= probe_radius; z += probe_step) {
            if (const auto h = world_grid_->get_surface_voxel_y(x, z)) {
                highest = highest ? std::max(*highest, *h) : *h;
            }
        }
    }

    if (!highest) {
        return;
    }
    highest = ground_.value_or(*highest);

    auto scale    = static_cast<float32>(generator_params_.world_units_per_voxel);
    float32 cam_y = static_cast<float32>(*highest + eye_height) * scale;
    get_engine().get_camera().set_position({0.0f, cam_y, 0.0f});
    bench_altitude_ = cam_y;
    camera_placed_  = true;

    log::info(
        "camera at y {} -- {} voxels over the highest ground near the origin, which is {}",
        cam_y,
        eye_height,
        *highest
    );
}

auto testbed_app::world_waiting() const -> bool {
    return get_engine().is_world_loading();
}

[[nodiscard]] auto testbed_app::streaming_settled() const -> bool {
    const auto& system   = get_engine().get_world().system<ecs::world_grid_system>();
    const auto& renderer = get_engine().get_renderer();
    const auto backlog   = renderer.get_mesh_backlog();
    return system.streaming_settled() && system.light_settled() &&
        renderer.get_mesh_pool().get_pending_count() == 0 && backlog.waiting.empty() &&
        backlog.meshing.empty() && backlog.writing.empty();
}

}  // namespace vw::testbed
