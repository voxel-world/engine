export module vw.world:grid.world_edit_stream;

import std;
import vw.core;
import vw.world.content;
import :ecs;
import :physics;
import :grid.cell_activity;

export namespace vw::ecs {

struct cell_delta {
    vec3i cell;
    voxel before;
    voxel after;
    voxel_state before_state;
    voxel_state after_state;

    auto operator==(const cell_delta&) const -> bool = default;
};

struct cell_move {
    vec3i from;
    vec3i to;
    voxel value;
    voxel_state state;

    auto operator==(const cell_move&) const -> bool = default;
};

struct chunk_delta {
    vec3i coord;
    uint32 first            = 0;
    uint32 count            = 0;
    uint64 occupancy_serial = 0;
    ::vw::content::model_id model{};
    ::vw::content::model_revision before_revision = 0;
    ::vw::content::model_revision after_revision  = 0;
    uint8 boundaries                              = 0;
    bool emission                                 = false;
    bool activity                                 = false;
    bool motion_only                              = false;
    bool settled                                  = false;
    cell_activity active_pages{};
    std::vector<page_activity> active_cells{};
    std::vector<vec3i> surface_cells{};
};

struct cover_delta {
    vec3i cell;
    uint8 before;
    uint8 after;
};

struct fixture_delta {
    entity owner;
    physics::cell_box before;
    physics::cell_box after;
};

struct world_edit_batch {
    uint64 tick = 0;
    std::vector<chunk_delta> chunks;
    std::vector<cell_delta> cells;
    std::vector<cover_delta> cover;
    std::vector<fixture_delta> fixtures;
    std::vector<cell_move> moves;

    [[nodiscard]] auto cells_of(
        const chunk_delta& change
    ) const -> std::span<const cell_delta> {
        return std::span{cells}.subspan(change.first, change.count);
    }
};

class world_edit_stream final {
public:
    explicit world_edit_stream(
        uint64 first
    )
        : first_{first} {}

    [[nodiscard]] auto serial() const -> uint64 {
        return first_ + batches_.size();
    }
    [[nodiscard]] auto since(uint64 position) const
        -> std::optional<std::span<const world_edit_batch>>;
    auto publish(world_edit_batch& batch) -> void;

private:
    uint64 first_        = 0;
    std::size_t entries_ = 0;
    std::vector<world_edit_batch> batches_;
};

}  // namespace vw::ecs
