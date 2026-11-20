module vw.arena;

import std;
import vw.core;
import vw.world.content;
import vw.world;
import vw.gfx;

namespace vw::arena {

namespace {

auto ensure_directory(
    const std::filesystem::path& path
) -> std::expected<void, fs::file_error> {
    if (path.empty()) {
        return {};
    }
    const auto parent = path.parent_path();
    if (parent != path) {
        if (const auto created = ensure_directory(parent); !created) {
            return created;
        }
    }
    const auto created = fs::create_directory(path);
    if (!created) {
        return std::unexpected{created.error()};
    }
    return {};
}

using page_counts = std::array<uint64, 3>;

struct color_pages {
    uint64 dense = 0;

    [[nodiscard]] auto payload() const -> uint64 {
        return static_cast<uint64>(sizeof(vw::content::page_pool::page_type)) * dense;
    }

    auto operator==(const color_pages&) const -> bool = default;
};

auto sample_pool(
    const vw::content::page_pool& pool
) -> color_pages {
    return {pool.dense_count()};
}

auto describe_pages(
    const color_pages& pages
) -> json::object {
    return {
        {"dense", pages.dense},
        {"current_color_payload_bytes", pages.payload()},
    };
}

auto count_pages(
    vw::content::content_read_view model, page_counts& counts
) -> void {
    for (int32 z = 0; z < model.pages_z(); ++z) {
        for (int32 y = 0; y < model.pages_y(); ++y) {
            for (int32 x = 0; x < model.pages_x(); ++x) {
                ++counts[static_cast<std::size_t>(model.get_page_mode(x, y, z))];
            }
        }
    }
}

auto describe_modes(
    const page_counts& modes, uint64 models
) -> json::object {
    auto out = describe_pages({modes[2]});
    out.set("empty", modes[0]);
    out.set("uniform", modes[1]);
    out.set("models", models);
    return out;
}

auto describe_content_memory(
    const vw::content::voxel_content_memory& memory
) -> json::object {
    return {
        {"color_payload_bytes", memory.color_payload_bytes},
        {"color_directory_bytes", memory.color_directory_bytes},
        {"color_directory_capacity_bytes", memory.color_directory_capacity_bytes},
        {"color_ownership_capacity_bytes", memory.color_ownership_capacity_bytes},
        {"material_payload_bytes", memory.material_payload_bytes},
        {"material_capacity_bytes", memory.material_capacity_bytes},
        {"state_payload_bytes", memory.state_payload_bytes},
        {"state_capacity_bytes", memory.state_capacity_bytes},
    };
}

auto accumulate_memory(
    vw::content::voxel_content_memory& total, const vw::content::voxel_content_memory& added
) -> void {
    total.color_payload_bytes += added.color_payload_bytes;
    total.color_directory_bytes += added.color_directory_bytes;
    total.color_directory_capacity_bytes += added.color_directory_capacity_bytes;
    total.color_ownership_capacity_bytes += added.color_ownership_capacity_bytes;
    total.material_payload_bytes += added.material_payload_bytes;
    total.material_capacity_bytes += added.material_capacity_bytes;
    total.state_payload_bytes += added.state_payload_bytes;
    total.state_capacity_bytes += added.state_capacity_bytes;
}

auto workers_idle(
    const task_executor& jobs
) -> bool {
    const auto stats = jobs.get_stats();
    return stats.queued == 0 && stats.running == 0;
}

auto streaming_idle(
    gfx::engine& engine, const task_executor& executor
) -> bool {
    const auto& grid     = engine.get_world().system<ecs::world_grid_system>();
    const auto& stats    = grid.get_stats();
    const auto& renderer = engine.get_renderer();
    const auto backlog   = renderer.get_mesh_backlog();
    return stats.pending_count == 0 && stats.ready_count == 0 &&
        grid.get_loader_stats().queue_depth == 0 &&
        renderer.get_mesh_pool().get_pending_count() == 0 && backlog.waiting.empty() &&
        backlog.meshing.empty() && backlog.writing.empty() && workers_idle(executor);
}

}  // namespace

struct model_memory_probe_app::state {
    std::filesystem::path report_path;
    model_memory_probe_result* result;
    std::chrono::steady_clock::time_point began        = std::chrono::steady_clock::now();
    std::chrono::steady_clock::time_point stable_since = began;
    color_pages previous;
    color_pages sample_at_max_payload;
    uint64 samples         = 0;
    uint32 stable_frames   = 0;
    uint32 previous_chunks = 0;

    auto finish(
        gfx::engine& engine,
        const task_executor& executor,
        const arena_app& arena,
        bool settled,
        float64 elapsed
    ) -> void {
        auto& world             = engine.get_world();
        const auto& pool        = world.resource<vw::content::model_registry>().get_page_pool();
        const auto pool_pages   = sample_pool(pool);
        const auto& grid_system = world.system<ecs::world_grid_system>();
        const auto& grid_stats  = grid_system.get_stats();
        const auto* grid        = grid_system.grid();
        const auto& memory      = engine.get_stats();
        const auto backlog      = engine.get_renderer().get_mesh_backlog();
        json::object out{
            {"schema_version", 3},
            {"storage", "uniform_dense_8"},
            {"status", settled ? "settled" : "timeout"},
            {"scene", arena.model_memory_scene_started() ? "gameplay" : "base_scene_class_menu"},
            {"scene_ready", arena.model_memory_scene_ready()},
            {"elapsed_seconds", elapsed},
            {"workers_idle", workers_idle(executor)},
            {"resident_census_performed", settled},
            {"stable_frames", stable_frames},
            {"pool_active", describe_pages(pool_pages)},
            {"sample_at_max_observed_current_payload", describe_pages(sample_at_max_payload)},
            {"frame_samples", samples},
            {"pool_highwater_slot_bytes", pool.bytes_reserved()},
            {"pool_allocated_block_bytes", pool.allocated_bytes()},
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
            {"notes",
             json::array{
                 "Color payload counts allocated dense 8-cubed pages; uniform values are inline.",
                 "Material/state storage and descriptor overhead are excluded from color payload.",
                 "Content channel capacity includes its backing storage; do not add active payload "
                 "to capacity again.",
                 "Content inline objects and pool allocated blocks are separate from channel "
                 "capacities.",
                 "pool_highwater_slot_bytes excludes unused tails of allocated blocks; it is not "
                 "actual block memory.",
                 "Per-frame pool samples are observations, not exact concurrent peaks.",
                 "Observed color payload is not measured process RAM or commit growth.",
                 "No class is selected automatically; base_scene_class_menu includes normal "
                 "startup loading.",
                 "Residual pool pages belong to resources outside grid/ECS and any transient "
                 "owners; no exact attribution is claimed.",
                 "Settled staged columns may remain as the permanent terrain apron and are "
                 "included in pool totals.",
                 "Pool totals and legacy inline bytes exclude managed stores. Managed model "
                 "content is included in the ECS channel census; store metadata and retained "
                 "older roots are not attributed here.",
             }},
        };
        bool consistent = true;
        if (settled) {
            struct model_entry {
                const vw::content::model_resource* resource;
                uint64 key;
                bool terrain;
            };
            std::vector<model_entry> models;
            if (grid) {
                models.reserve(grid->chunk_count());
                grid->for_each_chunk([&](const vec3i&, const ecs::chunk& chunk) {
                    if (chunk.get_model()) {
                        models.push_back({&chunk.get_model(), chunk.get_model().key(), true});
                    }
                });
            }
            world.registry().for_each<ecs::model_component>(
                [&](ecs::entity, const ecs::model_component& component) {
                    if (component.resource) {
                        models.push_back({&component.resource, component.resource.key(), false});
                    }
                }
            );
            std::ranges::sort(models, [](const model_entry& a, const model_entry& b) {
                return a.key < b.key;
            });
            page_counts terrain_modes{};
            page_counts other_modes{};
            uint64 terrain_models     = 0;
            uint64 other_models       = 0;
            uint64 legacy_models      = 0;
            uint64 managed_models     = 0;
            uint64 legacy_dense_pages = 0;
            vw::content::voxel_content_memory terrain_memory;
            vw::content::voxel_content_memory other_memory;
            for (std::size_t i = 0; i < models.size();) {
                const auto* resource = models[i].resource;
                const uint64 key     = models[i].key;
                bool terrain         = false;
                do {
                    terrain = terrain || models[i].terrain;
                    ++i;
                } while (i < models.size() && models[i].key == key);
                page_counts modes{};
                count_pages(resource->read(), modes);
                auto& total_modes = terrain ? terrain_modes : other_modes;
                for (std::size_t channel = 0; channel < modes.size(); ++channel) {
                    total_modes[channel] += modes[channel];
                }
                if (resource->managed()) {
                    ++managed_models;
                } else {
                    ++legacy_models;
                    legacy_dense_pages += modes[2];
                }
                accumulate_memory(
                    terrain ? terrain_memory : other_memory, resource->read().memory()
                );
                ++(terrain ? terrain_models : other_models);
            }
            out.set("terrain_models", describe_modes(terrain_modes, terrain_models));
            out.set("other_ecs_models", describe_modes(other_modes, other_models));
            out.set("terrain_content_memory", describe_content_memory(terrain_memory));
            out.set("other_ecs_content_memory", describe_content_memory(other_memory));
            out.set(
                "census_legacy_model_inline_bytes",
                legacy_models * vw::content::model_resource::storage_inline_bytes()
            );
            out.set("census_managed_models", managed_models);
            const int64 dense =
                static_cast<int64>(pool_pages.dense) - static_cast<int64>(legacy_dense_pages);
            consistent = dense >= 0;
            out.set(
                "residual_pool_pages",
                json::object{
                    {"dense", dense},
                    {"current_color_payload_bytes",
                     static_cast<int64>(sizeof(vw::content::page_pool::page_type)) * dense},
                }
            );
        }
        out.set("census_consistent", consistent);
        const auto directory = ensure_directory(report_path.parent_path());
        result->completed    = true;
        if (!directory) {
            log::error("model memory report directory failed: {}", directory.error().describe());
        } else if (const auto written = fs::write_text(
                       report_path, json::dump(json::value{std::move(out)}, {.indent = 2})
                   );
                   !written) {
            log::error("model memory report failed: {}", written.error().describe());
        } else {
            result->success = settled && consistent;
            log::info(
                "model memory report: {}, status {}",
                report_path.string(),
                result->success ? "settled" : "failed"
            );
        }
        engine.shutdown();
    }
};

model_memory_probe_app::model_memory_probe_app(
    gfx::engine& eng,
    task_executor& executor,
    std::filesystem::path report_path,
    model_memory_probe_result& result
)
    : app{eng}, executor_{&executor}, arena_{eng, executor}, state_{std::make_unique<state>()} {
    state_->report_path = std::move(report_path);
    state_->result      = &result;
    log::info("model memory probe waits for a settled Arena; class selection remains manual");
}

model_memory_probe_app::~model_memory_probe_app() = default;

auto model_memory_probe_app::update(
    float32 delta_time
) -> void {
    arena_.update(delta_time);
    auto& engine          = get_engine();
    auto& probe           = *state_;
    const auto now        = std::chrono::steady_clock::now();
    const float64 elapsed = std::chrono::duration<float64>(now - probe.began).count();
    const auto& grid      = engine.get_world().system<ecs::world_grid_system>().get_stats();
    const auto pages =
        sample_pool(engine.get_world().resource<vw::content::model_registry>().get_page_pool());
    ++probe.samples;
    if (pages.payload() > probe.sample_at_max_payload.payload()) {
        probe.sample_at_max_payload = pages;
    }
    const bool idle = arena_.model_memory_scene_ready() && streaming_idle(engine, *executor_);
    if (!idle || pages != probe.previous || grid.loaded_count != probe.previous_chunks) {
        probe.stable_since  = now;
        probe.stable_frames = 0;
    } else {
        ++probe.stable_frames;
    }
    probe.previous        = pages;
    probe.previous_chunks = grid.loaded_count;
    const bool settled    = idle && elapsed >= 5.0 && probe.stable_frames >= 8 &&
        std::chrono::duration<float64>(now - probe.stable_since).count() >= 1.0;
    if (settled || elapsed >= 90.0) {
        probe.finish(engine, *executor_, arena_, settled, elapsed);
    }
}

auto model_memory_probe_app::render(
    float32 delta_time
) -> void {
    arena_.render(delta_time);
}

}  // namespace vw::arena
