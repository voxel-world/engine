export module vw.world:simulation.cell_step;

import std;
import vw.core;
import vw.world.content;
import :grid.coord_map;
import :grid.cell_activity;
import :grid.world_edit_stream;
import :systems.cell_simulation;
import :residency.shells;

export namespace vw::ecs {
class world_grid;
}

namespace vw::ecs {

struct page_turn {
    vec3i page;
    uint64 due;
};

struct cell_page_order {
    auto operator()(
        vec3i a, vec3i b
    ) const -> bool {
        return std::tie(a.y, a.z, a.x) < std::tie(b.y, b.z, b.x);
    }
};

struct cell_step_input {
    page_turn turn;
    cell_activity cells;
    cell_activity flying;
    ::vw::content::model_view voxels;
    ::vw::content::model_view below;
    const material_set* simulated = nullptr;
    bool closed                   = false;
    bool frozen                   = false;
    bool outside                  = false;
};

struct cell_step_result {
    cell_activity blocked;
    cell_activity deferred;
    cell_activity settled;
    std::vector<cell_move> moves;
};

struct cell_step_job {
    cell_step_input input;
    cell_step_result result;
};

struct cell_due {
    uint64 tick;
    cell_activity cells;
};

struct cell_page {
    std::vector<cell_due> turns;
    cell_activity blocked;
    cell_activity flying;
    std::size_t job = 0;

    [[nodiscard]] auto deadline() const -> std::optional<uint64> {
        if (turns.empty()) {
            return std::nullopt;
        }
        return turns.front().tick;
    }
};

struct cell_wake_page {
    cell_activity changed;
    cell_activity neighbours;
};

struct flight_slot {
    std::set<vec3i, cell_page_order> pages;
    uint32 moves = 0;
};

struct flight_hint {
    vec3i page{};
    uint64 earliest   = 0;
    uint64 tick       = 0;
    flight_slot* slot = nullptr;
};

class cell_schedule {
public:
    auto publish(world_grid& grid, world_edit_batch& batch) -> void;
    [[nodiscard]] auto next_tick(vec3i cell) const -> uint64;
    auto wake_box(world_grid& grid, vec3i low, vec3i high, world_edit_batch& batch) -> void;
    auto wake_sphere(world_grid& grid, vec3f center, float32 radius, world_edit_batch& batch)
        -> void;
    auto restore(world_grid& grid, vec3i coord, world_edit_batch& batch) -> void;
    auto forget(vec3i coord) -> void;
    auto residency_changed() -> void {
        checks_left_ = blocked_.size();
    }
    auto run(
        world_grid& grid,
        const residency_planner& planner,
        task_executor& executor,
        const cell_simulation_settings& settings,
        cell_simulation_stats& stats
    ) -> void;
    [[nodiscard]] auto idle() const -> bool {
        return turns_.empty() && checks_left_ == 0;
    }

private:
    auto update_deadline_(vec3i page, std::optional<uint64> before, std::optional<uint64> after)
        -> void;
    auto clear_if_empty_() -> void;
    auto activate_(
        world_grid& grid,
        vec3i cell,
        voxel value,
        const world_edit_batch& batch,
        flight_hint* flight = nullptr
    ) -> void;
    auto cancel_(vec3i cell) -> void;
    auto reserve_(
        vec3i page, uint64 earliest, const cell_simulation_settings& settings, flight_hint& hint
    ) -> uint64;
    auto release_(vec3i page, cell_page& work, const cell_activity& cells) -> void;
    auto note_activity_(vec3i page) -> void;
    auto flush_activity_(world_grid& grid, world_edit_batch& batch) -> void;
    auto schedule_(vec3i page, cell_page& work, uint64 tick, const cell_activity& cells) -> void;
    auto finish_(world_grid& grid, world_edit_batch& batch) -> void;
    auto wake_neighbours_(world_grid& grid, const world_edit_batch& batch) -> void;
    auto resume_(world_grid& grid, const residency_planner& planner, uint32 budget) -> void;
    auto prepare_(
        world_grid& grid,
        const residency_planner& planner,
        const page_turn& turn,
        const cell_activity& cells
    ) -> bool;
    auto select_(
        world_grid& grid,
        const residency_planner& planner,
        const cell_simulation_settings& settings,
        uint32& checks
    ) -> bool;
    auto collect_(
        world_grid& grid, const cell_simulation_settings& settings, uint32& starts, uint32& late
    ) -> void;
    auto apply_(world_grid& grid) -> bool;

    coord_map<vec3i, cell_page> pages_;
    std::map<uint64, std::set<vec3i, cell_page_order>> turns_;
    uint64 now_       = 0;
    uint32 scheduled_ = 0;
    uint32 deferred_  = 0;
    std::deque<vec3i> blocked_;
    std::vector<cell_step_job> jobs_;
    std::map<uint64, flight_slot> flights_;
    std::vector<std::size_t> candidates_;
    coord_map<vec3i, cell_wake_page> neighbours_;
    std::vector<vec3i> wake_pages_;
    std::vector<::vw::content::model_snapshot> snapshots_;
    std::vector<cell_move> moves_;
    std::vector<vec3i> touched_pages_;
    std::size_t count_       = 0;
    bool completing_         = false;
    bool restoring_          = false;
    std::size_t checks_left_ = 0;
};
}  // namespace vw::ecs
