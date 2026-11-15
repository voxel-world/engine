import std;

import vw.core;
import vw.world.content;
import vw.world;
import vw.gfx;

using namespace vw;

namespace {

using bench_clock = std::chrono::steady_clock;

constexpr int32 columns_across = 6;
constexpr float32 step_seconds = 1.0f / 60.0f;
const vec3f pull{0.0f, -300.0f, 0.0f};

struct terrain_world final {
    ecs::world world;
    vw::content::model_identity_pool identities;
    vw::content::page_pool pages;
    ecs::perlin_terrain_generator generator{
        identities, pages, ecs::perlin_terrain_generator::params{}
    };
    ecs::world_grid grid{world, ecs::perlin_terrain_generator::params{}.world_units_per_voxel};

    terrain_world() {
        for (int32 cx = -columns_across / 2; cx < columns_across / 2; ++cx) {
            for (int32 cz = -columns_across / 2; cz < columns_across / 2; ++cz) {
                ecs::gen_column column{cx, cz};
                ecs::terrain_context made{
                    .cx           = cx,
                    .cz           = cz,
                    .create_chunk = [&column](int32 y) -> ecs::chunk_data& {
                        return column.create_chunk(y, ecs::chunk_data{});
                    },
                };
                generator.generate(made);
                std::vector<int32> levels;
                for (auto& [y, data] : column.get_all_chunk_data()) {
                    static_cast<void>(grid.place_chunk(data.coord, std::move(data.volume)));
                    levels.push_back(y);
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

auto measure_particles(
    terrain_world& land, std::string_view name, uint32 edits_per_fountain
) -> void {
    constexpr uint32 fountains     = 25;
    constexpr uint32 born_per_step = 96;
    constexpr uint32 warm_steps    = 240;
    constexpr uint32 timed_steps   = 600;
    const physics::space bodies;
    gfx::particle_pool pool;
    const gfx::particle_kind spark = pool.add_recipe({
        .seconds         = 3.0f,
        .size            = 2.0f,
        .drag_per_second = 0.2f,
        .bounce          = 0.3f,
        .slide           = 0.5f,
    });
    std::mt19937 dice{19U};
    std::uniform_real_distribution<float32> unit{-1.0f, 1.0f};
    std::uniform_int_distribution<int32> around{-12, 12};
    const int32 units = land.grid.world_units_per_voxel();
    std::vector<vec3f> springs;
    for (uint32 index = 0; index < fountains; ++index) {
        const float32 x = static_cast<float32>(index % 5) * 600.0f - 1200.0f;
        const float32 z = static_cast<float32>(index / 5) * 600.0f - 1200.0f;
        springs.push_back({x, land.surface(x, z) + 40.0f, z});
    }
    std::vector<std::pair<vec3i, matter>> dug;
    const auto edit = [&] {
        for (const auto& [spot, kept] : dug) {
            land.grid.set_voxel(spot, kept);
        }
        dug.clear();
        for (const vec3f& spring : springs) {
            for (uint32 index = 0; index < edits_per_fountain; ++index) {
                const float32 x = spring.x + static_cast<float32>(around(dice) * units);
                const float32 z = spring.z + static_cast<float32>(around(dice) * units);
                const vec3i spot{
                    static_cast<int32>(std::floor(x / land.units())) * units,
                    static_cast<int32>(land.surface(x, z)) - units,
                    static_cast<int32>(std::floor(z / land.units())) * units,
                };
                dug.emplace_back(spot, land.grid.get_matter(spot));
                land.grid.set_voxel(spot, matter{});
            }
        }
    };
    float64 spent = 0.0;
    uint64 alive  = 0;
    uint64 seen   = land.grid.occupancy_serial();
    for (uint32 tick = 0; tick < warm_steps + timed_steps; ++tick) {
        if (edits_per_fountain > 0) {
            edit();
        }
        for (uint32 born = 0; born < born_per_step; ++born) {
            pool.spawn(
                spark,
                {
                    .position = springs[born % fountains],
                    .velocity =
                        {unit(dice) * 120.0f, 200.0f + unit(dice) * 80.0f, unit(dice) * 120.0f},
                }
            );
        }
        const ecs::grid_voxels field{land.grid};
        const auto start = bench_clock::now();
        if (const auto changes = land.grid.occupancy_changes_since(seen)) {
            pool.forget_open_cubes(*changes);
        } else {
            pool.forget_all_open_cubes();
        }
        seen = land.grid.occupancy_serial();
        pool.step(step_seconds, pull.y, &field, &bodies);
        if (tick >= warm_steps) {
            spent += std::chrono::duration<float64, std::nano>(bench_clock::now() - start).count();
            alive += pool.stats().alive;
        }
    }
    for (const auto& [spot, kept] : dug) {
        land.grid.set_voxel(spot, kept);
    }
    float64 check = 0.0;
    for (uint32 slot = 0; slot < pool.slot_count(); ++slot) {
        if (pool.is_alive(slot)) {
            check += static_cast<float64>(pool.position(slot).y);
        }
    }
    std::println(
        "{:<26} {:>10.1f} ns/particle  {:.3f} ms/step   alive {:>6.0f}   asleep at end {}   check "
        "{:.0f}",
        name,
        spent / static_cast<float64>(alive),
        spent / timed_steps * 1.0e-6,
        static_cast<float64>(alive) / timed_steps,
        pool.stats().asleep,
        check
    );
}

}  // namespace

auto main() -> int {
    terrain_world land;
    measure_particles(land, "particle.storm", 0);
    measure_particles(land, "particle.storm.dug", 2);
    return 0;
}
