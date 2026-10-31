export module vw.game:brain.path;

import std;

import vw.core;
import vw.ecs;
import vw.world;

namespace vw::game {

// см. docs/architecture/game-ai.md#ии-и-арена
template <typename V>
class cell_table final {
public:
    auto clear() -> void {
        count_ = 0;
        ++stamp_;
        if (stamp_ == 0) {
            slots_.assign(slots_.size(), slot{});
            stamp_ = 1;
        }
    }

    [[nodiscard]] auto size() const -> std::size_t {
        return count_;
    }

    [[nodiscard]] auto find(uint64 key) -> V* {
        if (slots_.empty()) {
            return nullptr;
        }
        slot* const all        = slots_.data();
        const std::size_t wrap = slots_.size() - 1;
        for (std::size_t at = home_(key);; at = (at + 1) & wrap) {
            if (all[at].stamp != stamp_) {
                return nullptr;
            }
            if (all[at].key == key) {
                return &all[at].value;
            }
        }
    }

    auto put(uint64 key, const V& value) -> V& {
        if ((count_ + 1) * 2 > slots_.size()) {
            grow_();
        }
        slot* const all        = slots_.data();
        const std::size_t wrap = slots_.size() - 1;
        for (std::size_t at = home_(key);; at = (at + 1) & wrap) {
            if (all[at].stamp != stamp_) {
                all[at] = {.key = key, .stamp = stamp_, .value = value};
                ++count_;
                return all[at].value;
            }
            if (all[at].key == key) {
                all[at].value = value;
                return all[at].value;
            }
        }
    }

private:
    struct slot {
        uint64 key   = 0;
        uint32 stamp = 0;
        V value{};
    };

    [[nodiscard]] auto home_(uint64 key) const -> std::size_t {
        return static_cast<std::size_t>((key * 0x9E3779B97F4A7C15ULL) >> shift_);
    }

    auto grow_() -> void {
        constexpr std::size_t first_size = 4096;

        std::vector<slot> old = std::move(slots_);
        const uint32 was      = stamp_;
        slots_.assign(std::max(old.size() * 2, first_size), slot{});
        shift_ = static_cast<uint32>(64 - std::countr_zero(slots_.size()));
        stamp_ = 1;
        count_ = 0;
        for (const slot& kept : old) {
            if (kept.stamp == was) {
                put(kept.key, kept.value);
            }
        }
    }

    std::vector<slot> slots_;
    std::size_t count_ = 0;
    uint32 stamp_      = 1;
    uint32 shift_      = 63;
};

}  // namespace vw::game

// см. docs/architecture/game-ai.md#ии-и-арена
export namespace vw::game {

struct walker_shape final {
    float32 half_width = 6.0f;
    float32 height     = 28.0f;
    float32 leg_voxels = 1.0f;
    int32 jump_voxels  = 0;
    int32 drop_voxels  = 0;

    [[nodiscard]] auto operator==(const walker_shape&) const -> bool = default;
};

struct path_limits final {
    uint32 max_nodes         = 1500;
    int32 reach_cells        = 96;
    int32 straight_cells     = 40;
    int32 floor_search_cells = 6;
    int32 crowd_cost         = 30;
    int32 jump_cost          = 12;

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

    // см. docs/architecture/game-ai.md#ии-и-арена
    [[nodiscard]] auto begin(
        const ecs::world_grid& grid, const walker_shape& walker, const vec3f& from, const vec3f& to
    ) -> bool;
    [[nodiscard]] auto advance(
        const ecs::world_grid& grid, uint32 nodes, std::vector<vec3f>& out
    ) -> std::optional<path_outcome>;

    [[nodiscard]] auto walks_straight(
        const ecs::world_grid& grid, const walker_shape& walker, const vec3f& from, const vec3f& to
    ) const -> bool;

    [[nodiscard]] auto stand_near(
        const ecs::world_grid& grid, const walker_shape& walker, const vec3f& point
    ) const -> std::optional<vec3f>;

    // см. docs/architecture/game-ai.md#ии-и-арена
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

    [[nodiscard]] auto memo_for_(const ecs::world_grid& grid, const walker_shape& walker) const
        -> cell_table<bool>*;

    path_limits limits_;
    cell_table<visited_cell> visited_;
    std::vector<open_cell> open_;
    std::vector<vec3f> crowd_;
    std::vector<vec3f> search_crowd_;
    mutable cell_table<bool> stand_memo_;
    mutable uint64 memo_serial_ = 0;
    mutable walker_shape memo_walker_;
    walker_shape search_walker_;
    vec3i start_{0, 0, 0};
    vec3i goal_{0, 0, 0};
    vec3i nearest_{0, 0, 0};
    int32 nearest_left_   = 0;
    uint32 last_expanded_ = 0;
};

}  // namespace vw::game
