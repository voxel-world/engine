export module vw.physics:voxels;

import std;

import vw.core;

// см. docs/architecture/physics.md#физика
export namespace vw::physics {

struct cell_box final {
    vec3i low{0, 0, 0};
    vec3i high{-1, -1, -1};

    [[nodiscard]] auto is_empty() const -> bool {
        return high.x < low.x || high.y < low.y || high.z < low.z;
    }

    [[nodiscard]] auto cell_count() const -> std::size_t {
        if (is_empty()) {
            return 0;
        }
        return static_cast<std::size_t>(high.x - low.x + 1) * static_cast<std::size_t>(high.y - low.y + 1) *
            static_cast<std::size_t>(high.z - low.z + 1);
    }

    [[nodiscard]] auto contains(const vec3i& cell) const -> bool {
        return cell.x >= low.x && cell.x <= high.x && cell.y >= low.y && cell.y <= high.y && cell.z >= low.z &&
            cell.z <= high.z;
    }

    [[nodiscard]] auto index_of(const vec3i& cell) const -> std::size_t {
        const auto wide = static_cast<std::size_t>(high.x - low.x + 1);
        const auto deep = static_cast<std::size_t>(high.z - low.z + 1);
        return (static_cast<std::size_t>(cell.y - low.y) * deep + static_cast<std::size_t>(cell.z - low.z)) * wide +
            static_cast<std::size_t>(cell.x - low.x);
    }
};

// см. docs/architecture/particles.md#система-воксельных-частиц
struct cell_probe final {
    bool solid      = false;
    bool fixture    = false;
    int32 open_side = 0;
};

enum class cell_kind : uint8 {
    unloaded,
    solid,
    open,
};

struct cell_cube final {
    cell_kind kind = cell_kind::unloaded;
    int32 side     = 1;
};

class voxel_field {
public:
    voxel_field()                                        = default;
    voxel_field(const voxel_field&)                      = default;
    voxel_field(voxel_field&&)                           = default;
    auto operator=(const voxel_field&) -> voxel_field&   = default;
    auto operator=(voxel_field&&) -> voxel_field&        = default;
    virtual ~voxel_field()                               = default;

    [[nodiscard]] virtual auto cell_units() const -> float32 = 0;
    [[nodiscard]] virtual auto read(const cell_box& region, std::span<uint8> solid) const -> bool = 0;

    // см. docs/architecture/physics.md#физика
    [[nodiscard]] virtual auto solid_at(const vec3i& cell) const -> bool {
        std::array<uint8, 1> one{};
        return read({.low = cell, .high = cell}, one) && one[0] != 0;
    }

    // см. docs/architecture/physics.md#физика
    [[nodiscard]] virtual auto holds_fixture(const vec3i&) const -> bool {
        return false;
    }

    [[nodiscard]] virtual auto probe(const vec3i& cell) const -> cell_probe {
        return {.solid = solid_at(cell), .fixture = holds_fixture(cell)};
    }

    // см. docs/architecture/physics.md#физика
    [[nodiscard]] virtual auto cube_at(const vec3i& cell) const -> cell_cube {
        std::array<uint8, 1> one{};
        if (!read({.low = cell, .high = cell}, one)) {
            return {};
        }
        return {.kind = one[0] != 0 ? cell_kind::solid : cell_kind::open};
    }

    // см. docs/architecture/physics.md#физика
    [[nodiscard]] virtual auto revision() const -> uint64 {
        return 0;
    }

    [[nodiscard]] virtual auto changed_since(uint64, const cell_box&) const -> bool {
        return true;
    }
};

[[nodiscard]] auto cells_under(const vec3f& low, const vec3f& high, float32 cell_units) -> cell_box;

class voxel_block final {
public:
    auto load(const voxel_field& field, const cell_box& region) -> bool;

    [[nodiscard]] auto region() const -> const cell_box& {
        return region_;
    }

    [[nodiscard]] auto is_loaded() const -> bool {
        return loaded_;
    }

    [[nodiscard]] auto is_solid(const vec3i& cell) const -> bool {
        return loaded_ && region_.contains(cell) && solid_[region_.index_of(cell)] != 0;
    }

private:
    cell_box region_;
    std::vector<uint8> solid_;
    bool loaded_ = false;
};

}  // namespace vw::physics
