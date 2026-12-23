export module vw.world:terrain.loader;
import :terrain.generator;
import :terrain.column;
import :storage.column_source;

import std;

import vw.core;
import vw.world.content;

export namespace vw::ecs {

class chunk_loader {
public:
    chunk_loader(
        std::unique_ptr<terrain_generator> generator, task_executor& jobs, int32 voxels_per_cell = 1
    );
    chunk_loader(std::unique_ptr<column_source> source, task_executor& jobs);
    ~chunk_loader();

    chunk_loader(const chunk_loader&)                    = delete;
    auto operator=(const chunk_loader&) -> chunk_loader& = delete;
    chunk_loader(chunk_loader&&)                         = delete;
    auto operator=(chunk_loader&&) -> chunk_loader&      = delete;

    auto request(vec2i coord) -> bool;
    auto wait_idle() -> void;

    [[nodiscard]] auto try_pop_completed() -> std::unique_ptr<terrain_column_draft>;
    [[nodiscard]] auto is_pending(vec2i coord) const -> bool;
    [[nodiscard]] auto pending_count() const -> uint32;
    [[nodiscard]] auto get_gen_stats() const -> column_gen_stats;
    [[nodiscard]] auto get_task_stats() const -> task_group_stats {
        return generation_jobs_.get_stats();
    }

    [[nodiscard]] auto voxels_per_cell() const -> int32 {
        return voxels_per_cell_;
    }

    [[nodiscard]] auto executor() const -> task_executor& {
        return *jobs_;
    }

    [[nodiscard]] auto source() const -> column_source* {
        return source_.get();
    }

private:
    auto generate_(vec2i coord) -> void;
    auto record_column_(uint64 elapsed_ns, uint64 chunks) -> void;

    std::unique_ptr<terrain_generator> generator_;
    std::unique_ptr<column_source> source_;
    task_executor* jobs_;
    task_group<vec2i> generation_jobs_;
    int32 voxels_per_cell_ = 1;
    std::queue<std::unique_ptr<terrain_column_draft>> completed_queue_;
    mutable std::mutex completed_mutex_;
    std::unordered_set<vec2i> pending_columns_;

    mutable std::mutex stats_mutex_;
    latency_histogram gen_latency_;
    uint64 gen_chunks_ = 0;
};

}  // namespace vw::ecs
