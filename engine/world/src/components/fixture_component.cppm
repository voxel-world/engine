export module vw.world:components.fixture;

import std;

import vw.core;
import vw.world.content;
import :ecs;

export namespace vw::ecs {

class world_grid;

// см. docs/architecture/world.md#мировая-сетка
struct fixture_component final {
    [[nodiscard]] auto is_seated() const -> bool {
        return seated_;
    }

    [[nodiscard]] auto is_broken() const -> bool {
        return broken_;
    }

    [[nodiscard]] auto get_chunk() const -> vec3i {
        return chunk_;
    }

private:
    friend class world_grid;
    friend class world_grid_system;
    friend struct world_edit_storage;

    vec3i chunk_{};
    bool seated_             = false;
    bool broken_             = false;
    bool seating_suppressed_ = false;
    uint64 lifetime_         = 0;
};

}  // namespace vw::ecs
