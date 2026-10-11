export module vw.game:brain.path;

import std;

import vw.core;
import vw.ecs;
import vw.world;

// см. docs/ENGINE.md#поиск-пути
export namespace vw::game {

struct walker_shape final {
    float32 half_width = 6.0f;
    float32 height     = 28.0f;
    float32 leg_voxels = 1.0f;

    [[nodiscard]] auto operator==(const walker_shape&) const -> bool = default;
};

struct path_limits final {
    uint32 max_nodes         = 1500;
    int32 reach_cells        = 96;
    int32 straight_cells     = 40;
    int32 floor_search_cells = 6;
    int32 crowd_cost         = 30;

    [[nodiscard]] auto operator==(const path_limits&) const -> bool = default;
};

enum class path_outcome : uint8 {
    none,
    partial,
    reached,
};

class path_search final {
public:
    [[nodiscard]] auto find(
        const ecs::world_grid& grid, const walker_shape& walker, const vec3f& from, const vec3f& to,
        std::vector<vec3f>& out
    ) -> path_outcome;

    [[nodiscard]] auto walks_straight(
        const ecs::world_grid& grid, const walker_shape& walker, const vec3f& from, const vec3f& to
    ) const -> bool;

    [[nodiscard]] auto stand_near(
        const ecs::world_grid& grid, const walker_shape& walker, const vec3f& point
    ) const -> std::optional<vec3f>;

    // см. docs/ENGINE.md#толпа
    auto set_crowd(std::span<const vec3f> standing) -> void;

    [[nodiscard]] auto limits() -> path_limits& {
        return limits_;
    }

    [[nodiscard]] auto get_last_expanded() const -> uint32 {
        return last_expanded_;
    }

private:
    struct visited_cell {
        uint64 parent  = 0;
        int32 cost     = 0;
        bool closed    = false;
    };

    struct open_cell {
        int32 rank = 0;
        int32 cost = 0;
        vec3i cell{0, 0, 0};

        [[nodiscard]] auto operator<(const open_cell& other) const -> bool {
            return rank > other.rank;
        }
    };

    path_limits limits_;
    std::unordered_map<uint64, visited_cell> visited_;
    std::vector<open_cell> open_;
    std::vector<vec3f> crowd_;
    std::unordered_map<uint64, bool> stand_memo_;
    uint32 last_expanded_ = 0;
};

}  // namespace vw::game
