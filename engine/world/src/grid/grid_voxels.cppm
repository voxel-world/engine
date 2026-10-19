export module vw.world:grid.voxels;

import std;

import vw.core;
import vw.physics;
import :grid.chunk;
import :grid.world_grid;

// см. docs/physics-plan.md#принципы
export namespace vw::ecs {

class grid_voxels final : public physics::voxel_field {
public:
    explicit grid_voxels(const world_grid& grid);

    [[nodiscard]] auto cell_units() const -> float32 override;
    [[nodiscard]] auto read(const physics::cell_box& region, std::span<uint8> solid) const -> bool override;
    [[nodiscard]] auto solid_at(const vec3i& cell) const -> bool override;
    [[nodiscard]] auto holds_fixture(const vec3i& cell) const -> bool override;
    [[nodiscard]] auto probe(const vec3i& cell) const -> physics::cell_probe override;

private:
    [[nodiscard]] auto chunk_of_(const vec3i& cell) const -> const chunk*;

    const world_grid* grid_;
    mutable const chunk* held_ = nullptr;
    mutable vec3i held_coord_{0, 0, 0};
    mutable bool held_known_ = false;
};

}  // namespace vw::ecs
