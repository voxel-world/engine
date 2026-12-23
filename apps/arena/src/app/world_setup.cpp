module vw.arena;

import std;

import vw.core;
import vw.world.content;
import vw.world;
import vw.game;
import vw.gfx.window;
import vw.gfx;

namespace vw::arena {

namespace {

auto floor_div(
    int32 value, int32 divisor
) -> int32 {
    return value >= 0 ? value / divisor : ((value + 1) / divisor) - 1;
}

auto spot_seed(
    vec3i cell
) -> uint64 {
    uint64 seed = 0x5eed'a7e4'0000'0001ULL;
    for (const int32 part : {cell.x, cell.y, cell.z}) {
        seed ^= static_cast<uint64>(static_cast<uint32>(part)) + 0x9e3779b97f4a7c15ULL +
            (seed << 6U) + (seed >> 2U);
    }
    return seed;
}

}  // namespace

arena_decorator::arena_decorator(
    ecs::perlin_terrain_generator::params params, vec2i centre
)
    : generator_{params}, centre_{centre}, units_{params.world_units_per_voxel} {}

auto arena_decorator::spots() -> std::span<const arena_fixture_spot> {
    static const std::vector<arena_fixture_spot> all = [] {
        std::vector<arena_fixture_spot> made{
            {.kind = chest_fixture, .offset = {-2, 3}},
            {.kind = altar_fixture, .offset = {2, 3}},
        };
        for (const vec2i at : training_ground::torch_offsets()) {
            made.push_back({.kind = torch_fixture, .offset = at});
        }
        return made;
    }();
    return all;
}

auto arena_decorator::floor_y_() -> std::optional<int32> {
    std::call_once(floor_once_, [this] {
        const int32 side = ecs::chunk::size;
        ecs::terrain_context context{
            .cx = floor_div(centre_.x, side), .cz = floor_div(centre_.y, side), .chunks = {}
        };
        generator_.generate(context);
        std::ranges::sort(context.chunks, std::ranges::greater{}, [](const auto& chunk) {
            return chunk.coord.y;
        });
        const vec3i local{centre_.x - (context.cx * side), 0, centre_.y - (context.cz * side)};
        for (const auto& chunk : context.chunks) {
            const auto view = chunk.voxels.read();
            for (int32 y = side - 1; y >= 0; --y) {
                if (!view.voxel_at({local.x, y, local.z}).color.is_empty()) {
                    floor_ = (chunk.coord.y * side) + y;
                    return;
                }
            }
        }
    });
    return floor_;
}

auto arena_decorator::decorate(
    ::vw::content::tile_coord, std::span<ecs::terrain_column_draft> columns
) -> void {
    const auto floor = floor_y_();
    if (!floor) {
        return;
    }
    const int32 side = ecs::chunk::size;
    for (const arena_fixture_spot& spot : spots()) {
        const vec3i cell{centre_.x + spot.offset.x, *floor + 1, centre_.y + spot.offset.y};
        const vec3i chunk{
            floor_div(cell.x, side), floor_div(cell.y, side), floor_div(cell.z, side)
        };
        const auto column =
            std::ranges::find(columns, vec2i{chunk.x, chunk.z}, &ecs::terrain_column_draft::coord);
        if (column == columns.end()) {
            continue;
        }
        auto held = std::ranges::find(column->chunks, chunk.y, [](const auto& draft) {
            return draft.coord.y;
        });
        if (held == column->chunks.end()) {
            auto air = ::vw::content::model_draft::create(vec3i{side}, units_);
            if (!air) {
                continue;
            }
            column->chunks.push_back(
                {.coord = chunk, .voxels = std::move(*air), .cover = {}, .sky = {}, .fixtures = {}}
            );
            held = std::prev(column->chunks.end());
        }
        ::vw::content::fixture_record record{
            .kind     = std::string{spot.kind},
            .cell     = cell - (chunk * side),
            .rotation = 0,
            .variant  = 0,
            .blocks   = {},
        };
        if (spot.kind == chest_fixture) {
            game::chest_component sealed;
            sealed.loot_seed = spot_seed(cell);
            record.blocks.push_back({
                .tag     = std::string{game::chest_state_tag},
                .version = game::chest_state_version,
                .bytes   = game::encode_chest_state(sealed),
            });
        }
        held->fixtures.push_back(std::move(record));
    }
}

auto setup_world_grid(
    ecs::world& world, task_executor& executor
) -> world_setup_result {
    constexpr log::log_category lc{"arena"};

    ecs::perlin_terrain_generator::params params{};
    if (auto loaded =
            ecs::load_terrain_settings("assets/data/world_gen.json", world.catalog(), params)) {
        params = std::move(*loaded);
    } else {
        log::warn(
            lc, "world generation settings not loaded, built-in ones are used: {}", loaded.error()
        );
    }

    auto generator = std::make_unique<ecs::perlin_terrain_generator>(params);
    auto store     = ::vw::content::world_store::in_memory(
        {.generator = "perlin", .generator_settings = {}},
        ::vw::content::catalog_versions::engine_defaults()
    );
    auto tiles = std::make_unique<ecs::tile_generator>(
        store, std::move(generator), params.world_units_per_voxel
    );
    tiles->set_decorator(std::make_shared<arena_decorator>(params, vec2i{0, 0}));

    auto& gs = world.system<ecs::world_grid_system>();
    game::register_chest_state(gs.fixture_codecs());
    gs.set_grid(std::make_unique<ecs::world_grid>(world, params.world_units_per_voxel));
    gs.set_loader(std::make_unique<ecs::chunk_loader>(std::move(tiles), executor));
    gs.set_saver(std::make_unique<ecs::chunk_saver>(store, executor));

    const auto chunk_units = static_cast<float32>(ecs::chunk::size * params.world_units_per_voxel);

    world.system<gfx::lod_system>().set_default_base_distance(
        gfx::lod_base_chunks_behind_fog(ecs::default_view_distance) * chunk_units
    );

    return {.generator_params = params};
}

}  // namespace vw::arena
