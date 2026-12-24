export module vw.world:grid.voxels;

import std;

import vw.core;
import vw.world.content;
import :physics;
import :grid.chunk;
import :grid.world_grid;

export namespace vw::ecs {

class grid_voxels final : public physics::voxel_field {
public:
    explicit grid_voxels(const world_grid& grid);

    [[nodiscard]] auto cell_units() const -> float32 override;
    [[nodiscard]] auto read(const physics::cell_box& region, std::span<uint8> solid) const
        -> bool override;
    [[nodiscard]] auto solid_at(const vec3i& cell) const -> bool override;
    [[nodiscard]] auto holds_fixture(const vec3i& cell) const -> bool override;
    [[nodiscard]] auto probe(const vec3i& cell) const -> physics::cell_probe override;
    [[nodiscard]] auto cube_at(const vec3i& cell) const -> physics::cell_cube override;
    [[nodiscard]] auto revision() const -> uint64 override;
    [[nodiscard]] auto changed_since(uint64 revision, const physics::cell_box& region) const
        -> bool override;

private:
    [[nodiscard]] auto chunk_of_(const vec3i& cell) const -> const chunk*;
    [[nodiscard]] auto absent_stone_(const vec3i& cell) const -> bool;
    [[nodiscard]] auto column_loaded_(const vec3i& cell) const -> bool;
    [[nodiscard]] auto filled_(const chunk& held, const vec3i& local) const -> bool;
    [[nodiscard]] auto terrain_probe_(const vec3i& cell) const -> physics::cell_probe;

    const world_grid* grid_;
    world_read_context context_;
};

}  // namespace vw::ecs
