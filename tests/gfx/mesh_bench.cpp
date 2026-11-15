import std;

import vw.core;
import vw.world.content;
import vw.world;
import vw.gfx;

using namespace vw;

namespace {

using bench_clock = std::chrono::steady_clock;

constexpr int32 columns_across = 8;
constexpr std::size_t repeats  = 7;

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
};

struct drawn_chunk final {
    vw::content::model_resource model;
    std::shared_ptr<const vw::content::model_boundary> boundary;
};

auto digest_of(
    const gfx::mesh& made, uint64 into
) -> uint64 {
    for (const gfx::quad& one : made.quads) {
        into = (into ^ one.data0) * 1099511628211ULL;
        into = (into ^ one.data1) * 1099511628211ULL;
    }
    return into;
}

auto median_of(
    std::vector<float64> takes
) -> float64 {
    std::ranges::sort(takes);
    return takes[takes.size() / 2];
}

auto measure_step(
    const std::vector<drawn_chunk>& chunks, int32 lod_step
) -> void {
    gfx::mesh_generation_storage storage;
    std::vector<float64> takes;
    uint64 quads   = 0;
    uint64 digest  = 14695981039346656037ULL;
    uint32 swaying = 0;
    for (std::size_t repeat = 0; repeat < repeats; ++repeat) {
        quads         = 0;
        digest        = 14695981039346656037ULL;
        swaying       = 0;
        float64 spent = 0.0;
        for (const drawn_chunk& one : chunks) {
            const gfx::mesh_source source{
                .voxels = one.model.read(), .boundary = one.boundary.get()
            };
            const auto start     = bench_clock::now();
            const gfx::mesh made = gfx::greedy_mesh_generator::generate_mesh_data(
                storage, source, {.lod_step = lod_step}
            );
            spent += std::chrono::duration<float64, std::micro>(bench_clock::now() - start).count();
            quads += made.quads.size();
            digest = digest_of(made, digest);
            swaying += made.sways ? 1U : 0U;
        }
        takes.push_back(spent / static_cast<float64>(chunks.size()));
    }
    std::println(
        "mesh.step{}                {:>9.1f} us/chunk   quads {:>8}   swaying {:>4}   check {}",
        lod_step,
        median_of(takes),
        quads,
        swaying,
        digest
    );
}

auto measure_snapshot(
    const std::vector<drawn_chunk>& chunks
) -> void {
    std::vector<float64> takes;
    for (std::size_t repeat = 0; repeat < repeats; ++repeat) {
        float64 spent = 0.0;
        for (const drawn_chunk& one : chunks) {
            const auto start = bench_clock::now();
            const auto copy  = one.model.snapshot();
            spent += std::chrono::duration<float64, std::micro>(bench_clock::now() - start).count();
        }
        takes.push_back(spent / static_cast<float64>(chunks.size()));
    }
    std::println("mesh.snapshot              {:>9.1f} us/chunk", median_of(takes));
}

auto describe_content_memory(
    const terrain_world& land
) -> void {
    vw::content::voxel_content_memory total;
    uint64 models = 0;
    land.grid.for_each_chunk([&](const vec3i&, const ecs::chunk& chunk) {
        if (const auto model = chunk.get_model()) {
            const auto held = model.read().memory();
            total.color_payload_bytes += held.color_payload_bytes;
            total.color_directory_bytes += held.color_directory_bytes;
            total.color_directory_capacity_bytes += held.color_directory_capacity_bytes;
            total.color_ownership_capacity_bytes += held.color_ownership_capacity_bytes;
            total.material_payload_bytes += held.material_payload_bytes;
            total.material_capacity_bytes += held.material_capacity_bytes;
            total.state_payload_bytes += held.state_payload_bytes;
            total.state_capacity_bytes += held.state_capacity_bytes;
            ++models;
        }
    });
    std::println(
        "content.bytes models {} inline {} color {} directory {} directory_capacity {} "
        "ownership_capacity {} "
        "material {} material_capacity {} state {} state_capacity {}",
        models,
        models * vw::content::model_resource::storage_inline_bytes(),
        total.color_payload_bytes,
        total.color_directory_bytes,
        total.color_directory_capacity_bytes,
        total.color_ownership_capacity_bytes,
        total.material_payload_bytes,
        total.material_capacity_bytes,
        total.state_payload_bytes,
        total.state_capacity_bytes
    );
}

}  // namespace

auto main() -> int {
    const auto start = bench_clock::now();
    terrain_world land;
    std::vector<drawn_chunk> chunks;
    land.grid.for_each_chunk([&](const vec3i&, const ecs::chunk& held) {
        if (!held.is_drawn() || held.get_fill() != vw::content::model_fill::mixed) {
            return;
        }
        const auto& volume = held.get_volume();
        chunks.push_back({
            .model    = held.get_model(),
            .boundary = volume != nullptr ? volume->share_boundary() : nullptr,
        });
    });
    std::println(
        "mesh_bench: {} mixed drawn chunks of {} in {}x{} columns, built in {:.0f} ms",
        chunks.size(),
        land.grid.chunk_count(),
        columns_across,
        columns_across,
        std::chrono::duration<float64, std::milli>(bench_clock::now() - start).count()
    );
    measure_step(chunks, 1);
    measure_step(chunks, 2);
    measure_step(chunks, 4);
    measure_snapshot(chunks);
    describe_content_memory(land);
    return 0;
}
