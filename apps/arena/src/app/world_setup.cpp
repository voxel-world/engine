module vw.arena;

import std;

import vw.core;
import vw.world.content;
import vw.world;
import vw.game.worldgen;
import vw.game.world_options;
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

constexpr std::string_view training_object = "arena.training_fixtures";

class training_shape final : public ecs::object_shape {
public:
    explicit training_shape(
        vec3i centre
    ) {
        for (const arena_fixture_spot& spot : arena_fixture_spots()) {
            placed_.push_back(
                {.kind = spot.kind, .cell = centre + vec3i{spot.offset.x, 0, spot.offset.y}}
            );
        }
    }

    [[nodiscard]] auto touches(
        vec3i chunk
    ) const -> bool override {
        return std::ranges::any_of(placed_, [&](const placed_fixture& held) {
            return chunk_of_(held.cell) == chunk;
        });
    }

    auto fill(
        ecs::terrain_chunk_draft& chunk
    ) const -> void override {
        for (const placed_fixture& held : placed_) {
            if (chunk_of_(held.cell) != chunk.coord) {
                continue;
            }
            ::vw::content::fixture_record record{
                .kind     = std::string{held.kind},
                .cell     = held.cell - (chunk.coord * ecs::chunk::size),
                .rotation = 0,
                .variant  = 0,
                .blocks   = {},
            };
            if (held.kind == chest_fixture) {
                game::chest_component sealed;
                sealed.loot_seed = spot_seed(held.cell);
                record.blocks.push_back({
                    .tag     = std::string{game::chest_state_tag},
                    .version = game::chest_state_version,
                    .bytes   = game::encode_chest_state(sealed),
                });
            }
            chunk.fixtures.push_back(std::move(record));
        }
    }

private:
    struct placed_fixture {
        std::string_view kind{};
        vec3i cell{};
    };

    [[nodiscard]] static auto chunk_of_(
        vec3i cell
    ) -> vec3i {
        const int32 side = ecs::chunk::size;
        return {floor_div(cell.x, side), floor_div(cell.y, side), floor_div(cell.z, side)};
    }

    std::vector<placed_fixture> placed_;
};

class training_builder final : public ecs::object_builder {
public:
    [[nodiscard]] auto shape_of(
        const ::vw::content::placed_object& object
    ) const -> std::shared_ptr<const ecs::object_shape> override {
        if (object.numbers.size() != 3) {
            return nullptr;
        }
        return std::make_shared<const training_shape>(
            vec3i{object.numbers[0], object.numbers[1], object.numbers[2]}
        );
    }
};

class arena_planner final : public ecs::region_planner {
public:
    arena_planner(
        std::shared_ptr<const ecs::region_planner> base,
        std::shared_ptr<const game::relief_noise> relief,
        vec2i centre
    )
        : base_{std::move(base)}, relief_{std::move(relief)}, centre_{centre} {}

    [[nodiscard]] auto plan(
        ::vw::content::region_id region
    ) const -> ::vw::content::region_plan override {
        auto made        = base_->plan(region);
        const auto floor = relief_->surface_height_at(centre_.x, centre_.y);
        const auto home  = relief_->get_regions().region_at(
            static_cast<float64>(centre_.x), static_cast<float64>(centre_.y)
        );
        if (!floor || region != home) {
            return made;
        }
        int32 reach = 0;
        for (const arena_fixture_spot& spot : arena_fixture_spots()) {
            reach = std::max({reach, std::abs(spot.offset.x), std::abs(spot.offset.y)});
        }
        const vec3i at{centre_.x, *floor + 1, centre_.y};
        made.objects.push_back({
            .kind    = std::string{training_object},
            .bounds  = {.low = at - vec3i{reach, 0, reach}, .high = at + vec3i{reach, 0, reach}},
            .numbers = {at.x, at.y, at.z},
        });
        return made;
    }

private:
    std::shared_ptr<const ecs::region_planner> base_;
    std::shared_ptr<const game::relief_noise> relief_;
    vec2i centre_;
};

}  // namespace

auto arena_fixture_spots() -> std::span<const arena_fixture_spot> {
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

auto add_arena_fixtures(
    ecs::generation_levels& levels, std::shared_ptr<const game::relief_noise> relief, vec2i centre
) -> void {
    levels.planner =
        std::make_shared<const arena_planner>(levels.planner, std::move(relief), centre);
    levels.objects.add(std::string{training_object}, std::make_shared<const training_builder>());
}

auto setup_world_grid(
    ecs::world& world, task_executor& executor, const game::world_options& options
) -> world_setup_result {
    constexpr log::log_category lc{"arena"};

    auto params = options.base();
    const auto file =
        options.file.empty() ? std::filesystem::path{"assets/data/world_gen.json"} : options.file;
    if (auto loaded = game::load_terrain_settings(file, world.catalog(), params)) {
        params = std::move(*loaded);
    } else if (options.settings.prototype || !options.file.empty()) {
        throw std::runtime_error(std::format("cannot load {}: {}", file.string(), loaded.error()));
    } else {
        log::warn(
            lc, "world generation settings not loaded, built-in ones are used: {}", loaded.error()
        );
    }

    const auto relief = std::make_shared<const game::relief_noise>(params, options.settings);
    auto levels       = game::overworld_levels(relief);
    std::optional<game::dungeon_layout> dungeon;
    if (options.settings.prototype) {
        const auto home = levels.planner->plan(game::region_registry::id_of({0, 0}));
        for (const auto& object : home.objects) {
            if (object.kind == game::dungeon_object) {
                dungeon = game::unpack_dungeon(object);
                break;
            }
        }
        if (!dungeon) {
            throw std::runtime_error(
                std::format("no home dungeon for seed {}", options.settings.seed)
            );
        }
    } else {
        add_arena_fixtures(levels, relief, vec2i{0, 0});
    }
    auto store = ::vw::content::world_store::in_memory(
        {.generator = "perlin", .generator_settings = {}},
        ::vw::content::catalog_versions::engine_defaults()
    );
    auto tiles = std::make_unique<ecs::generation_queue>(
        store, std::move(levels), executor, params.world_units_per_voxel
    );

    auto& gs = world.system<ecs::world_grid_system>();
    game::register_chest_state(gs.fixture_codecs());
    gs.set_grid(std::make_unique<ecs::world_grid>(world, params.world_units_per_voxel));
    gs.set_generator(std::move(tiles));
    gs.set_saver(std::make_unique<ecs::checkpoint_writer>(store, executor));

    const auto chunk_units = static_cast<float32>(ecs::chunk::size * params.world_units_per_voxel);

    world.system<gfx::lod_system>().set_default_base_distance(
        gfx::lod_base_chunks_behind_fog(ecs::default_view_distance) * chunk_units
    );

    return {.generator_params = std::move(params), .dungeon = std::move(dungeon)};
}

}  // namespace vw::arena
