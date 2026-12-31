module vw.testing;

import std;

import vw.core;
import vw.world.content;
import vw.world;
import vw.game.worldgen;

namespace vw::testing {

namespace {

constexpr int32 chunk_side = ecs::chunk::size;

using column_chunks = std::map<int32, ecs::chunk_data>;

auto floor_div(
    int32 value, int32 divisor
) -> int32 {
    return value >= 0 ? value / divisor : (value - divisor + 1) / divisor;
}

auto flat_chunk(
    const flat_ground& ground, int32 level
) -> content::model_draft {
    auto draft      = content::model_draft::create(vec3i{chunk_side}).value();
    const int32 top = ground.surface_y - (level * chunk_side);
    for (int32 y = 0; y <= top; ++y) {
        const voxel value = y == top ? ground.top : ground.body;
        for (int32 z = 0; z < chunk_side; ++z) {
            for (int32 x = 0; x < chunk_side; ++x) {
                draft.set_voxel({x, y, z}, value).value();
            }
        }
    }
    return draft;
}

auto publish(
    ecs::world& w, std::vector<ecs::terrain_chunk_draft>& drafts
) -> column_chunks {
    auto& store = w.system<ecs::model_system>().store();
    column_chunks published;
    for (auto& draft : drafts) {
        auto chunk        = std::move(draft).publish(store).value();
        const int32 level = chunk.coord.y;
        published.emplace(level, std::move(chunk));
    }
    return published;
}

auto fill_faces(
    ecs::world& w, std::unordered_map<vec2i, column_chunks>& columns
) -> void {
    const auto& swaying = w.catalog().materials.swaying();
    for (auto& [coord, chunks] : columns) {
        for (auto& [level, chunk] : chunks) {
            for (const spatial::cube::face face : spatial::cube::faces) {
                const vec3i at    = chunk.coord + spatial::cube::normal_offset(face);
                const auto beside = columns.find(vec2i{at.x, at.z});
                if (beside == columns.end() || beside->second.empty()) {
                    continue;
                }
                const auto neighbor = beside->second.find(at.y);
                if (neighbor != beside->second.end()) {
                    chunk.volume->set_boundary_slice(
                        face, neighbor->second.volume->read_voxels(), swaying
                    );
                } else if (at.y > beside->second.rbegin()->first) {
                    chunk.volume->set_boundary_air(face);
                }
            }
        }
    }
}

auto place_columns(
    ecs::world& w, std::unordered_map<vec2i, column_chunks> columns, int32 view_distance
) -> ecs::world_grid& {
    fill_faces(w, columns);

    auto& grid = *w.system<ecs::world_grid_system>().grid();
    for (auto& [coord, chunks] : columns) {
        std::vector<int32> levels;
        for (auto& [level, chunk] : chunks) {
            static_cast<void>(
                grid.place_chunk(chunk.coord, std::move(chunk.volume), std::move(chunk.owner))
            );
            levels.push_back(level);
        }
        grid.register_column(coord, std::move(levels));
    }

    const auto viewer =
        w.create().with<ecs::transform_component>().with<ecs::world_view_component>().get_entity();
    w.edit<ecs::world_view_component>(viewer).shells.visible.radius = view_distance;
    return grid;
}

}  // namespace

auto level_plains() -> game::terrain_params {
    game::terrain_params terrain{};
    terrain.world_bottom_y = -192;
    game::plains_biome level{};
    level.height   = 0.0F;
    terrain.biomes = {level};
    return terrain;
}

planned_terrain::planned_terrain(
    game::terrain_params params, game::world_settings settings
)
    : relief_{std::make_shared<const game::relief_noise>(std::move(params), settings)}
    , levels_{game::overworld_levels(relief_)} {}

auto planned_terrain::region(
    content::region_id id
) -> std::shared_ptr<const ecs::planned_region> {
    const std::scoped_lock lock{mutex_};
    auto& held = regions_[id];
    if (!held) {
        held = ecs::prepare_region(levels_.objects, levels_.planner->plan(id));
    }
    return held;
}

auto planned_terrain::column(
    vec2i coord
) -> ecs::terrain_column_draft {
    std::vector<std::shared_ptr<const ecs::planned_region>> regions;
    const auto raster = levels_.layout->raster_of(content::tile_of_column(coord));
    for (const auto id : ecs::regions_in(raster)) {
        regions.push_back(region(id));
    }
    return ecs::assemble_column(
        *levels_.tiles, regions, coord, relief_->params().world_units_per_voxel
    );
}

auto lay_ground(
    ecs::world& w, const flat_ground& ground
) -> ecs::world_grid& {
    w.system<ecs::world_grid_system>().set_grid(
        std::make_unique<ecs::world_grid>(w, ground.units_per_voxel)
    );

    const int32 level                 = floor_div(ground.surface_y, chunk_side);
    const auto shape                  = flat_chunk(ground, level);
    const content::model_view pattern = shape.read();

    std::unordered_map<vec2i, column_chunks> columns;
    for (int32 cz = -ground.reach; cz <= ground.reach; ++cz) {
        for (int32 cx = -ground.reach; cx <= ground.reach; ++cx) {
            std::vector<ecs::terrain_chunk_draft> drafts;
            drafts.push_back({
                .coord  = {cx, level, cz},
                .voxels = content::copy_draft(pattern).value(),
                .cover  = {},
            });
            columns.emplace(vec2i{cx, cz}, publish(w, drafts));
        }
    }
    return place_columns(w, std::move(columns), ground.view_distance);
}

auto lay_terrain(
    ecs::world& w, std::unique_ptr<ecs::tile_builder> generator, const terrain_ground& ground
) -> ecs::world_grid& {
    w.system<ecs::world_grid_system>().set_grid(
        std::make_unique<ecs::world_grid>(w, ground.units_per_voxel)
    );

    std::unordered_map<vec2i, column_chunks> columns;
    for (int32 cz = -ground.reach; cz <= ground.reach; ++cz) {
        for (int32 cx = -ground.reach; cx <= ground.reach; ++cx) {
            ecs::terrain_context context{.cx = cx, .cz = cz, .voxels_per_cell = 1, .chunks = {}};
            generator->build_column(context);
            ecs::terrain_column_draft column{
                .coord  = {cx, cz},
                .chunks = std::move(context.chunks),
                .solid  = std::move(context.solid),
            };
            while (!column.solid.empty()) {
                static_cast<void>(column.chunk_at(column.solid.front().y, ground.units_per_voxel));
            }
            columns.emplace(column.coord, publish(w, column.chunks));
        }
    }
    return place_columns(w, std::move(columns), ground.view_distance);
}

}  // namespace vw::testing
