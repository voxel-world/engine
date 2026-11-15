module vw.arena;

import std;

import vw.core;
import vw.world.content;
import vw.world;
import vw.gfx.window;
import vw.gfx;

namespace vw::arena {

auto setup_world_grid(
    gfx::engine& engine
) -> world_setup_result {
    auto& world    = engine.get_world();
    auto& registry = world.resource<vw::content::model_registry>();

    constexpr log::log_category lc{"arena"};

    ecs::perlin_terrain_generator::params params{};
    if (auto loaded = ecs::load_terrain_settings(
            "assets/data/world_gen.json", engine.get_voxel_registry(), params
        )) {
        params = std::move(*loaded);
    } else {
        log::warn(
            lc, "world generation settings not loaded, built-in ones are used: {}", loaded.error()
        );
    }

    auto generator = std::make_unique<ecs::perlin_terrain_generator>(
        registry.get_identity_pool(), registry.get_page_pool(), params
    );

    auto& jobs = engine.get_jobs();
    auto& gs   = world.system<ecs::world_grid_system>();
    gs.set_grid(std::make_unique<ecs::world_grid>(world, params.world_units_per_voxel));
    gs.set_loader(std::make_unique<ecs::chunk_loader>(std::move(generator), jobs));

    const auto chunk_units = static_cast<float32>(ecs::chunk::size * params.world_units_per_voxel);

    world.system<gfx::lod_system>().set_default_base_distance(
        gfx::lod_base_chunks_behind_fog(ecs::default_view_distance) * chunk_units
    );

    return {.generator_params = params};
}

}  // namespace vw::arena
