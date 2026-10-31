export module vw.world:grid.voxels;

import std;

import vw.core;
import vw.asset;
import vw.physics;
import :grid.chunk;
import :grid.world_grid;

// см. docs/architecture/physics.md#физика
export namespace vw::ecs {

class grid_voxels final : public physics::voxel_field {
public:
    explicit grid_voxels(const world_grid& grid);

    [[nodiscard]] auto cell_units() const -> float32 override;
    [[nodiscard]] auto read(const physics::cell_box& region, std::span<uint8> solid) const -> bool override;
    [[nodiscard]] auto solid_at(const vec3i& cell) const -> bool override;
    [[nodiscard]] auto holds_fixture(const vec3i& cell) const -> bool override;
    [[nodiscard]] auto probe(const vec3i& cell) const -> physics::cell_probe override;
    [[nodiscard]] auto cube_at(const vec3i& cell) const -> physics::cell_cube override;
    [[nodiscard]] auto revision() const -> uint64 override;
    [[nodiscard]] auto changed_since(uint64 revision, const physics::cell_box& region) const -> bool override;

private:
    [[nodiscard]] auto chunk_of_(const vec3i& cell) const -> const chunk*;
    [[nodiscard]] auto column_loaded_(const vec3i& cell) const -> bool;
    [[nodiscard]] auto filled_(const chunk& held, const vec3i& local) const -> bool;

    const world_grid* grid_;
    mutable const chunk* held_ = nullptr;
    mutable const asset::model* held_model_ = nullptr;
    mutable vec3i held_coord_{0, 0, 0};
    mutable bool held_known_ = false;
    mutable vec2i seen_column_{0, 0};
    mutable bool seen_column_loaded_ = false;
    mutable bool seen_column_known_  = false;
};

}  // namespace vw::ecs
