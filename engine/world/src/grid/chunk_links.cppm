export module vw.world.content:grid.chunk_links;

import std;

import vw.core;

export namespace vw::content {

struct chunk_pocket {
    static constexpr int32 face_span = 8;

    spatial::cube::per_face<uint64> faces{};

    static constexpr int32 volume_span = 4;
    uint64 volume                      = 0;

    [[nodiscard]] static constexpr auto volume_bit(
        int32 x, int32 y, int32 z, int32 block
    ) -> uint64 {
        return uint64{1}
        << ((((y / block) * volume_span) + (z / block)) * volume_span + (x / block));
    }

    [[nodiscard]] auto holds(
        int32 x, int32 y, int32 z, int32 block
    ) const -> bool {
        return (volume & volume_bit(x, y, z, block)) != 0;
    }

    [[nodiscard]] auto touches(
        spatial::cube::face face
    ) const -> bool {
        return faces[face] != 0;
    }

    [[nodiscard]] auto meets(
        const chunk_pocket& other, spatial::cube::face face
    ) const -> bool {
        return (faces[face] & other.faces[spatial::cube::opposite(face)]) != 0;
    }

    [[nodiscard]] static auto wide_open() -> chunk_pocket {
        chunk_pocket pocket;
        std::ranges::fill(pocket.faces, ~uint64{0});
        return pocket;
    }
};

struct cell_links {
    // см. docs/architecture/world.md#мировая-сетка
    static constexpr std::size_t max_pockets = 63;

    std::vector<chunk_pocket> pockets;
    bool merged = false;

    [[nodiscard]] auto is_sealed() const -> bool {
        return pockets.empty();
    }
};

struct chunk_links {
    static constexpr int32 cell_size      = 32;
    static constexpr int32 cells_per_side = voxel_occupancy::side / cell_size;
    static constexpr int32 cell_count     = cells_per_side * cells_per_side * cells_per_side;

    std::array<cell_links, cell_count> cells;

    [[nodiscard]] static constexpr auto cell_index(
        int32 x, int32 y, int32 z
    ) -> int32 {
        return (((y * cells_per_side) + z) * cells_per_side) + x;
    }

    [[nodiscard]] auto is_sealed() const -> bool {
        return std::ranges::all_of(cells, [](const cell_links& c) -> bool {
            return c.is_sealed();
        });
    }
};

struct chunk_link_scratch {
    std::vector<uint64> masks;
    std::vector<int32> row_begin;
    std::vector<uint8> seen;
    std::vector<int32> stack;
};

[[nodiscard]] auto build_chunk_links(const voxel_occupancy& occupancy, chunk_link_scratch& scratch)
    -> chunk_links;

[[nodiscard]] auto build_chunk_links(const voxel_occupancy& occupancy) -> chunk_links;

}  // namespace vw::content
