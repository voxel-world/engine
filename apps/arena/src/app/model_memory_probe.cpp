module vw.arena;

import std;
import vw.core;
import vw.asset;
import vw.ecs;
import vw.world;
import vw.gfx;

namespace vw::arena {

namespace {

using page_counts = std::array<uint64, 5>;

struct color_pages {
    uint64 binary = 0;
    uint64 palette = 0;
    uint64 dense = 0;

    [[nodiscard]] auto payload() const -> uint64 {
        return 64 * binary + 272 * palette + 512 * dense;
    }

    [[nodiscard]] auto projected() const -> uint64 {
        return 512 * (binary + palette + dense);
    }

    [[nodiscard]] auto delta() const -> uint64 {
        return 448 * binary + 240 * palette;
    }

    auto operator==(const color_pages&) const -> bool = default;
};

auto sample_pool(const asset::page_pool& pool) -> color_pages {
    return {pool.binary_count(), pool.palette_count(), pool.dense_count()};
}

auto describe_pages(const color_pages& pages) -> json::object {
    return {
        {"binary", pages.binary}, {"palette", pages.palette}, {"dense", pages.dense},
        {"current_color_payload_bytes", pages.payload()},
        {"projected_color_payload_bytes", pages.projected()},
        {"delta_color_payload_bytes", pages.delta()},
    };
}

auto count_pages(const asset::model& model, page_counts& counts) -> void {
    for (int32 z = 0; z < model.pages_z(); ++z) {
        for (int32 y = 0; y < model.pages_y(); ++y) {
            for (int32 x = 0; x < model.pages_x(); ++x) {
                ++counts[static_cast<std::size_t>(model.get_page_mode(x, y, z))];
            }
        }
    }
}

auto describe_modes(const page_counts& modes, uint64 models) -> json::object {
    auto out = describe_pages({modes[3], modes[4], modes[2]});
    out.set("empty", modes[0]);
    out.set("uniform", modes[1]);
    out.set("models", models);
    return out;
}

auto workers_idle(const job_system& jobs) -> bool {
    for (const auto lane : {job_lane::terrain, job_lane::mesh, job_lane::light}) {
        const auto stats = jobs.get_lane_stats(lane);
        if (stats.queued != 0 || stats.running != 0) {
            return false;
        }
    }
    return true;
}

auto streaming_idle(gfx::engine& engine) -> bool {
    const auto& grid = engine.get_world().system<ecs::world_grid_system>();
    const auto& stats = grid.get_stats();
    const auto& renderer = engine.get_renderer();
    const auto backlog = renderer.get_mesh_backlog();
    return stats.pending_count == 0 && stats.ready_count == 0 &&
        grid.get_loader_stats().queue_depth == 0 &&
        renderer.get_mesh_pool().get_pending_count() == 0 &&
        backlog.waiting.empty() && backlog.meshing.empty() && backlog.writing.empty() &&
        workers_idle(engine.get_jobs());
}

}

struct model_memory_probe_app::state {
    std::filesystem::path report_path;
    model_memory_probe_result* result;
    std::chrono::steady_clock::time_point began = std::chrono::steady_clock::now();
    std::chrono::steady_clock::time_point stable_since = began;
    color_pages previous;
    color_pages sample_at_max_payload;
    uint64 max_observed_delta = 0;
    uint64 max_observed_projected = 0;
    uint64 samples = 0;
    uint32 stable_frames = 0;
    uint32 previous_chunks = 0;

    auto finish(gfx::engine& engine, const arena_app& arena, bool settled, float64 elapsed) -> void {
        auto& world = engine.get_world();
        auto& jobs = engine.get_jobs();
        if (settled) {
            jobs.drain(job_lane::terrain);
            jobs.drain(job_lane::mesh);
            jobs.drain(job_lane::light);
        }
        const auto& pool = world.resource<asset::model_registry>().get_page_pool();
        const auto pool_pages = sample_pool(pool);
        const auto& grid_system = world.system<ecs::world_grid_system>();
        const auto& grid_stats = grid_system.get_stats();
        const auto* grid = grid_system.grid();
        const auto& memory = engine.get_stats();
        const auto backlog = engine.get_renderer().get_mesh_backlog();
        json::object out{
            {"status", settled ? "settled" : "timeout"},
            {"scene", arena.model_memory_scene_started() ? "gameplay" : "base_scene_class_menu"},
            {"scene_ready", arena.model_memory_scene_ready()},
            {"elapsed_seconds", elapsed},
            {"workers_idle", workers_idle(jobs)},
            {"resident_census_performed", settled},
            {"stable_frames", stable_frames},
            {"pool_active", describe_pages(pool_pages)},
            {"sample_at_max_observed_current_payload", describe_pages(sample_at_max_payload)},
            {"max_observed_delta_bytes", max_observed_delta},
            {"max_observed_projected_payload_bytes", max_observed_projected},
            {"frame_samples", samples},
            {"pool_highwater_slot_bytes", pool.bytes_reserved()},
            {"pool_free_slots", pool.free_count()},
            {"ram_current_bytes", memory.ram_usage_bytes},
            {"ram_observed_peak_bytes", memory.ram_peak_bytes},
            {"commit_current_bytes", memory.commit_bytes},
            {"commit_observed_peak_bytes", memory.commit_peak_bytes},
            {"loaded_chunks", grid_stats.loaded_count},
            {"drawn_chunks", grid_stats.drawn_count},
            {"columns", grid ? grid->column_count() : 0U},
            {"entities", static_cast<uint64>(world.registry().alive_entities().size())},
            {"grid_pending", grid_stats.pending_count},
            {"grid_ready", grid_stats.ready_count},
            {"grid_staged", grid_stats.staged_count},
            {"loader_queue", grid_system.get_loader_stats().queue_depth},
            {"mesh_pending", engine.get_renderer().get_mesh_pool().get_pending_count()},
            {"mesh_waiting", static_cast<uint64>(backlog.waiting.size())},
            {"mesh_meshing", static_cast<uint64>(backlog.meshing.size())},
            {"mesh_writing", static_cast<uint64>(backlog.writing.size())},
            {"notes", json::array{
                "Only color page payload changes; material/state channels and descriptor overhead are unchanged.",
                "Projection maps every binary/palette page to dense without additional uniform folding.",
                "pool_highwater_slot_bytes excludes unused tails of allocated blocks; it is not actual block memory.",
                "Per-frame pool samples use three separate locks and are observations, not exact concurrent peaks.",
                "Observed payload delta is not measured process RAM or commit growth.",
                "No class is selected automatically; base_scene_class_menu includes normal startup loading.",
                "Residual pool pages belong to resources outside grid/ECS and any transient owners; no exact attribution is claimed.",
                "Settled staged columns may remain as the permanent terrain apron and are included in pool totals.",
            }},
        };
        bool consistent = true;
        if (settled) {
            struct model_entry {
                const asset::model* model;
                bool terrain;
            };
            std::vector<model_entry> models;
            if (grid) {
                models.reserve(grid->chunk_count());
                grid->for_each_chunk([&](const vec3i&, const ecs::chunk& chunk) {
                    if (chunk.get_model()) {
                        models.push_back({chunk.get_model().get(), true});
                    }
                });
            }
            world.registry().for_each<ecs::model_component>([&](ecs::entity, const ecs::model_component& component) {
                if (component.model) {
                    models.push_back({component.model.get(), false});
                }
            });
            std::ranges::sort(models, [](const model_entry& a, const model_entry& b) {
                return std::less<const asset::model*>{}(a.model, b.model);
            });
            page_counts terrain_modes{};
            page_counts other_modes{};
            uint64 terrain_models = 0;
            uint64 other_models = 0;
            for (std::size_t i = 0; i < models.size();) {
                const auto* model = models[i].model;
                bool terrain = false;
                do {
                    terrain = terrain || models[i].terrain;
                    ++i;
                } while (i < models.size() && models[i].model == model);
                count_pages(*model, terrain ? terrain_modes : other_modes);
                ++(terrain ? terrain_models : other_models);
            }
            out.set("terrain_models", describe_modes(terrain_modes, terrain_models));
            out.set("other_ecs_models", describe_modes(other_modes, other_models));
            const int64 binary = static_cast<int64>(pool_pages.binary) - static_cast<int64>(terrain_modes[3] + other_modes[3]);
            const int64 palette = static_cast<int64>(pool_pages.palette) - static_cast<int64>(terrain_modes[4] + other_modes[4]);
            const int64 dense = static_cast<int64>(pool_pages.dense) - static_cast<int64>(terrain_modes[2] + other_modes[2]);
            consistent = binary >= 0 && palette >= 0 && dense >= 0;
            out.set("residual_pool_pages", json::object{
                {"binary", binary}, {"palette", palette}, {"dense", dense},
                {"delta_color_payload_bytes", 448 * binary + 240 * palette},
            });
        }
        out.set("census_consistent", consistent);
        std::error_code error;
        if (!report_path.parent_path().empty()) {
            std::filesystem::create_directories(report_path.parent_path(), error);
        }
        result->completed = true;
        if (error) {
            log::error("model memory report directory failed: {}", error.message());
        } else if (const auto written = fs::write_text(report_path, json::dump(json::value{std::move(out)}, {.indent = 2})); !written) {
            log::error("model memory report failed: {}", fs::describe(written.error()));
        } else {
            result->success = settled && consistent;
            log::info("model memory report: {}, status {}", report_path.string(), result->success ? "settled" : "failed");
        }
        engine.shutdown();
    }
};

model_memory_probe_app::model_memory_probe_app(
    gfx::engine& eng, std::filesystem::path report_path, model_memory_probe_result& result
)
    : app{eng}, arena_{eng}, state_{std::make_unique<state>()} {
    state_->report_path = std::move(report_path);
    state_->result = &result;
    log::info("model memory probe waits for a settled Arena; class selection remains manual");
}

model_memory_probe_app::~model_memory_probe_app() = default;

auto model_memory_probe_app::update(float32 delta_time) -> void {
    arena_.update(delta_time);
    auto& engine = get_engine();
    auto& probe = *state_;
    const auto now = std::chrono::steady_clock::now();
    const float64 elapsed = std::chrono::duration<float64>(now - probe.began).count();
    const auto& grid = engine.get_world().system<ecs::world_grid_system>().get_stats();
    const auto pages = sample_pool(engine.get_world().resource<asset::model_registry>().get_page_pool());
    ++probe.samples;
    if (pages.payload() > probe.sample_at_max_payload.payload()) {
        probe.sample_at_max_payload = pages;
    }
    probe.max_observed_delta = std::max(probe.max_observed_delta, pages.delta());
    probe.max_observed_projected = std::max(probe.max_observed_projected, pages.projected());
    const bool idle = arena_.model_memory_scene_ready() && streaming_idle(engine);
    if (!idle || pages != probe.previous || grid.loaded_count != probe.previous_chunks) {
        probe.stable_since = now;
        probe.stable_frames = 0;
    } else {
        ++probe.stable_frames;
    }
    probe.previous = pages;
    probe.previous_chunks = grid.loaded_count;
    const bool settled = idle && elapsed >= 5.0 && probe.stable_frames >= 8 &&
        std::chrono::duration<float64>(now - probe.stable_since).count() >= 1.0;
    if (settled || elapsed >= 90.0) {
        probe.finish(engine, arena_, settled, elapsed);
    }
}

auto model_memory_probe_app::render(float32 delta_time) -> void {
    arena_.render(delta_time);
}

}
