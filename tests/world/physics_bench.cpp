import std;

import vw.core;
import vw.world.content;
import vw.world;
import vw.game.worldgen;

using namespace vw;

namespace {

using bench_clock = std::chrono::steady_clock;

constexpr int32 columns_across        = 6;
constexpr std::size_t repeats         = 7;
constexpr uint32 query_count          = 4096;
constexpr physics::layer_mask things  = 1U << 2;
constexpr physics::layer_mask walkers = 1U << 3;
constexpr float32 step_seconds        = 1.0f / 60.0f;
const vec3f pull{0.0f, -300.0f, 0.0f};

struct terrain_world final {
    ecs::world world;
    game::perlin_terrain_generator generator{game::perlin_terrain_generator::params{}};
    ecs::world_grid grid{world, game::perlin_terrain_generator::params{}.world_units_per_voxel};

    terrain_world() {
        for (int32 cx = -columns_across / 2; cx < columns_across / 2; ++cx) {
            for (int32 cz = -columns_across / 2; cz < columns_across / 2; ++cz) {
                ecs::terrain_context made{
                    .cx = cx,
                    .cz = cz,
                };
                generator.generate(made);
                std::vector<int32> levels;
                for (auto& draft : made.chunks) {
                    auto data =
                        std::move(draft).publish(world.system<ecs::model_system>().store()).value();
                    static_cast<void>(
                        grid.place_chunk(data.coord, std::move(data.volume), std::move(data.owner))
                    );
                    levels.push_back(data.coord.y);
                }
                std::ranges::sort(levels);
                grid.register_column({cx, cz}, std::move(levels));
            }
        }
    }

    [[nodiscard]] auto units() const -> float32 {
        return static_cast<float32>(grid.world_units_per_voxel());
    }

    [[nodiscard]] auto reach() const -> float32 {
        return static_cast<float32>(columns_across / 2 * ecs::chunk::size - 8) * units();
    }

    [[nodiscard]] auto surface(
        float32 x, float32 z
    ) const -> float32 {
        const auto cell = [&](float32 at) { return static_cast<int32>(std::floor(at / units())); };
        const auto top  = grid.get_surface_voxel_y(cell(x), cell(z));
        return top ? static_cast<float32>(*top + 1) * units() : 0.0f;
    }
};

struct ray final {
    vec3f from;
    vec3f to;
};

template <typename Body>
auto measure(
    std::string_view name, uint32 operations, Body&& body
) -> void {
    std::array<float64, repeats> runs{};
    uint64 sink = 0;
    for (float64& run : runs) {
        const auto start = bench_clock::now();
        sink += body();
        run = std::chrono::duration<float64, std::nano>(bench_clock::now() - start).count() /
            static_cast<float64>(operations);
    }
    std::ranges::sort(runs);
    std::println(
        "{:<26} {:>10.1f} ns/op   min {:>9.1f}   max {:>9.1f}   check {}",
        name,
        runs[repeats / 2],
        runs.front(),
        runs.back(),
        sink % 100000U
    );
}

auto random_rays(
    const terrain_world& land, std::mt19937& dice, float32 least, float32 most, bool level
) -> std::vector<ray> {
    std::uniform_real_distribution<float32> across{-land.reach(), land.reach()};
    std::uniform_real_distribution<float32> unit{0.0f, 1.0f};
    std::vector<ray> made;
    made.reserve(query_count);
    while (made.size() < query_count) {
        const float32 x      = across(dice);
        const float32 z      = across(dice);
        const float32 turn   = unit(dice) * 6.2831853f;
        const float32 length = (least + (most - least) * unit(dice)) * land.units();
        if (level) {
            const vec3f from{x, land.surface(x, z) + 24.0f, z};
            const vec3f way{std::cos(turn), (unit(dice) - 0.5f) * 0.1f, std::sin(turn)};
            made.push_back({.from = from, .to = from + math::normalize(way) * length});
        } else {
            const vec3f from{x, land.surface(x, z) + (1.0f + 3.0f * unit(dice)) * land.units(), z};
            const float32 rise = -1.0f + 1.2f * unit(dice);
            const vec3f way{std::cos(turn), rise, std::sin(turn)};
            made.push_back({.from = from, .to = from + math::normalize(way) * length});
        }
    }
    return made;
}

auto lying_boxes(
    const terrain_world& land, std::mt19937& dice, uint32 count
) -> std::vector<physics::oriented_box> {
    std::uniform_real_distribution<float32> across{-land.reach(), land.reach()};
    std::uniform_real_distribution<float32> size{4.0f, 12.0f};
    std::vector<physics::oriented_box> made;
    made.reserve(count);
    while (made.size() < count) {
        const float32 x = across(dice);
        const float32 z = across(dice);
        const vec3f half{size(dice), size(dice) * 0.6f, size(dice)};
        made.push_back({.center = {x, land.surface(x, z) + half.y - 0.2f, z}, .half = half});
    }
    return made;
}

auto measure_queries(
    const terrain_world& land
) -> void {
    std::mt19937 dice{7U};
    const ecs::grid_voxels field{land.grid};

    const auto short_rays = random_rays(land, dice, 2.0f, 8.0f, false);
    const auto long_rays  = random_rays(land, dice, 40.0f, 48.0f, true);
    physics::space empty_space;
    const auto cast_all = [&](const physics::space& bodies, const std::vector<ray>& rays) {
        uint64 hits = 0;
        for (const ray& one : rays) {
            if (const auto hit = bodies.cast_ray(&field, one.from, one.to, physics::every_layer)) {
                hits += 1 + static_cast<uint64>(hit->share * 100.0f);
            }
        }
        return hits;
    };
    measure("ray.voxels.short", query_count, [&] { return cast_all(empty_space, short_rays); });
    measure("ray.voxels.long", query_count, [&] { return cast_all(empty_space, long_rays); });

    physics::space crowded;
    for (const auto& box : lying_boxes(land, dice, 1000)) {
        static_cast<void>(
            crowded.add({.box = box, .layer = things, .motion = physics::body_motion::fixed})
        );
    }
    measure("ray.bodies.short", query_count, [&] { return cast_all(crowded, short_rays); });
    measure("ray.bodies.long", query_count, [&] { return cast_all(crowded, long_rays); });

    const auto boxes = lying_boxes(land, dice, query_count);
    physics::voxel_block block;
    measure("block.load", query_count, [&] {
        uint64 loaded = 0;
        for (const auto& box : boxes) {
            const auto region = physics::voxel_contact_finder::region_for(box, land.units());
            loaded += block.load(field, region) && block.is_solid(region.low) ? 1U : 0U;
        }
        return loaded;
    });

    physics::space resting;
    std::vector<physics::body_id> placed;
    for (const auto& box : lying_boxes(land, dice, 1000)) {
        placed.push_back(resting.add({
            .box           = box,
            .layer         = things,
            .motion        = physics::body_motion::loose,
            .collides_with = things,
        }));
    }
    std::vector<physics::body_contact> touched;
    measure("touching", static_cast<uint32>(placed.size()), [&] {
        uint64 found = 0;
        for (const physics::body_id body : placed) {
            static_cast<void>(resting.touching(&field, body, things, touched, 0.5f));
            found += touched.size();
        }
        return found;
    });

    measure("sweep.fall", static_cast<uint32>(boxes.size()), [&] {
        uint64 hits = 0;
        for (const auto& box : boxes) {
            physics::oriented_box high = box;
            high.center.y += 80.0f;
            if (const auto hit = empty_space.sweep(&field, high, {0.0f, -160.0f, 0.0f}, things)) {
                hits += 1 + static_cast<uint64>(hit->share * 100.0f);
            }
        }
        return hits;
    });

    constexpr uint32 probe_steps = 16;
    measure("probe.particle", query_count * probe_steps, [&] {
        uint64 solid = 0;
        for (const ray& one : short_rays) {
            const vec3f stride = (one.to - one.from) * (1.0f / static_cast<float32>(probe_steps));
            vec3f at           = one.from;
            for (uint32 step = 0; step < probe_steps; ++step) {
                const vec3i cell{
                    static_cast<int32>(std::floor(at.x / land.units())),
                    static_cast<int32>(std::floor(at.y / land.units())),
                    static_cast<int32>(std::floor(at.z / land.units())),
                };
                solid += field.probe(cell).solid ? 1U : 0U;
                at = at + stride;
            }
        }
        return solid;
    });
}

struct heap_tally final {
    float64 spent = 0.0;
    float64 worst = 0.0;
    uint64 awake  = 0;
    uint64 ticks  = 0;
    uint64 reused = 0;
    std::vector<uint32> asleep;

    auto print(
        std::string_view name
    ) const -> void {
        const auto [fewest, most] = std::ranges::minmax(asleep);
        float64 sum               = 0.0;
        for (const uint32 one : asleep) {
            sum += one;
        }
        std::println(
            "{:<26} {:>10.3f} ms/step  worst {:>7.3f}   awake {:>6.1f}   reused {:>6.1f}   asleep "
            "at end {:.1f} ({}..{})",
            name,
            spent / static_cast<float64>(ticks),
            worst,
            static_cast<float64>(awake) / static_cast<float64>(ticks),
            static_cast<float64>(reused) / static_cast<float64>(ticks),
            sum / static_cast<float64>(asleep.size()),
            fewest,
            most
        );
    }
};

auto heap_round(
    terrain_world& land, uint32 count, uint32 seed, heap_tally& settle, heap_tally& walked
) -> void {
    const ecs::grid_voxels field{land.grid};
    physics::space bodies;
    physics::solver steps;
    std::mt19937 dice{seed};
    std::uniform_real_distribution<float32> spread{-48.0f, 48.0f};
    constexpr std::array<vec3f, 3> halves{
        vec3f{6.0f, 6.0f, 6.0f}, vec3f{10.0f, 8.0f, 12.0f}, vec3f{16.0f, 10.0f, 16.0f}
    };
    const float32 ground = land.surface(0.0f, 0.0f);
    for (uint32 index = 0; index < count; ++index) {
        const vec3f half = halves[index % halves.size()];
        const float32 x  = spread(dice);
        const float32 z  = spread(dice);
        static_cast<void>(bodies.add({
            .box =
                {.center = {x, ground + 40.0f + static_cast<float32>(index / 20) * 26.0f, z},
                 .half   = half},
            .layer         = things,
            .motion        = physics::body_motion::loose,
            .voxel         = {.mass = half.x * half.y * half.z / 216.0f},
            .collides_with = things | walkers,
        }));
    }

    const auto run = [&](heap_tally& tally, uint32 ticks, auto&& before_step) {
        for (uint32 tick = 0; tick < ticks; ++tick) {
            before_step(tick);
            const auto start = bench_clock::now();
            steps.step(bodies, &field, step_seconds, pull);
            const float64 took =
                std::chrono::duration<float64, std::milli>(bench_clock::now() - start).count();
            tally.spent += took;
            tally.worst = std::max(tally.worst, took);
            tally.awake += steps.report().awake;
            tally.reused += steps.report().reused;
        }
        tally.ticks += ticks;
        tally.asleep.push_back(steps.report().asleep);
    };

    run(settle, 900, [](uint32) {});

    const vec3f walker_half{10.0f, 27.0f, 10.0f};
    const physics::body_id walker = bodies.add({
        .box           = {.center = {-90.0f, ground + 40.0f, 0.0f}, .half = walker_half},
        .layer         = walkers,
        .motion        = physics::body_motion::driven,
        .collides_with = things,
    });
    run(walked, 900, [&](uint32 tick) {
        const float32 way           = (tick / 180) % 2 == 0 ? 60.0f : -60.0f;
        physics::oriented_box moved = bodies.box_of(walker);
        moved.center.x += way * step_seconds;
        moved.center.y = land.surface(moved.center.x, moved.center.z) + walker_half.y;
        bodies.place(walker, moved);
        bodies.set_velocity(walker, {way, 0.0f, 0.0f});
    });
}

auto measure_heap(
    terrain_world& land, uint32 count
) -> void {
    constexpr std::array<uint32, 5> seeds{11U, 12U, 13U, 14U, 15U};
    heap_tally settle;
    heap_tally walked;
    for (const uint32 seed : seeds) {
        heap_round(land, count, seed, settle, walked);
    }
    settle.print(std::format("solver.heap{}.settle", count));
    walked.print(std::format("solver.heap{}.walked", count));
}

struct wide_world final {
    static constexpr int32 across = 64;
    static constexpr int32 levels = 4;

    ecs::world world;
    ecs::world_grid grid{world, 16};

    wide_world() {
        auto air =
            world.system<vw::ecs::model_system>()
                .publish_static(
                    vw::content::model_draft::create(
                        {ecs::chunk::size, ecs::chunk::size, ecs::chunk::size}
                    )
                        .value()
                )
                .value();
        for (int32 cx = -across / 2; cx < across / 2; ++cx) {
            for (int32 cz = -across / 2; cz < across / 2; ++cz) {
                std::vector<int32> held;
                for (int32 cy = 0; cy < levels; ++cy) {
                    static_cast<void>(grid.place_chunk(
                        {cx, cy, cz}, std::make_shared<vw::content::chunk_volume>(air)
                    ));
                    held.push_back(cy);
                }
                grid.register_column({cx, cz}, std::move(held));
            }
        }
    }
};

auto measure_lookups(
    const ecs::world_grid& grid, std::string_view name, int32 across, int32 levels
) -> void {
    std::mt19937 dice{17U};
    std::uniform_int_distribution<int32> sideways{-across / 2 - 1, across / 2};
    std::uniform_int_distribution<int32> level{-2, levels + 1};
    std::vector<vec3i> coords;
    coords.reserve(query_count);
    while (coords.size() < query_count) {
        coords.push_back({sideways(dice), level(dice), sideways(dice)});
    }
    measure(std::format("{}.find_chunk", name), query_count, [&] {
        uint64 found = 0;
        for (const vec3i& coord : coords) {
            found += grid.find_chunk(coord) != nullptr ? 1U : 0U;
        }
        return found;
    });
    measure(std::format("{}.has_column", name), query_count, [&] {
        uint64 found = 0;
        for (const vec3i& coord : coords) {
            found += grid.has_column({coord.x, coord.z}) ? 1U : 0U;
        }
        return found;
    });
}

auto measure_edits(
    terrain_world& land
) -> void {
    std::mt19937 dice{13U};
    std::uniform_real_distribution<float32> across{-land.reach(), land.reach()};
    std::vector<vec3i> spots;
    spots.reserve(query_count);
    const auto units = land.grid.world_units_per_voxel();
    while (spots.size() < query_count) {
        const float32 x = across(dice);
        const float32 z = across(dice);
        spots.push_back({
            static_cast<int32>(std::floor(x / land.units())) * units,
            static_cast<int32>(land.surface(x, z)) - units,
            static_cast<int32>(std::floor(z / land.units())) * units,
        });
    }
    measure("edit.dig_and_fill", query_count * 2, [&] {
        uint64 changed = 0;
        for (const vec3i& spot : spots) {
            const voxel kept = land.grid.get_voxel(spot);
            land.grid.set_voxel(spot, voxel{});
            land.grid.set_voxel(spot, kept);
            changed += kept.is_empty() ? 0U : 1U;
        }
        return changed;
    });
}

}  // namespace

auto main() -> int {
    const auto start = bench_clock::now();
    terrain_world land;
    std::println(
        "physics_bench: {} chunks in {}x{} columns, {} units a voxel, built in {:.0f} ms",
        land.grid.chunk_count(),
        columns_across,
        columns_across,
        land.grid.world_units_per_voxel(),
        std::chrono::duration<float64, std::milli>(bench_clock::now() - start).count()
    );
    measure_queries(land);
    measure_lookups(land.grid, "grid", columns_across, 12);
    {
        const wide_world wide;
        measure_lookups(wide.grid, "wide", wide_world::across, wide_world::levels);
    }
    measure_heap(land, 100);
    measure_heap(land, 300);
    measure_edits(land);
    return 0;
}
