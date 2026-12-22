export module vw.core:model.occupancy;

import std;

import :types;
import :voxel.colors;
import :voxel.catalog;
import :voxel.materials;
import :model.pages;

export namespace vw::content {

struct face_occupancy {
    static constexpr int32 side = 64;

    std::array<uint64, side> rows{};

    [[nodiscard]] auto test(
        int32 a, int32 b
    ) const -> bool {
        return ((rows[b] >> a) & 1U) != 0;
    }

    auto set(
        int32 a, int32 b
    ) -> void {
        rows[b] |= uint64{1} << a;
    }

    auto clear() -> void {
        rows.fill(0);
    }
};

struct voxel_occupancy {
    static constexpr int32 side = 64;

    std::array<uint64, side * side> rows{};
    std::array<uint64, side * side> zrows{};

    auto clear() -> void {
        rows.fill(0);
        zrows.fill(0);
    }

    [[nodiscard]] auto row(
        int32 y, int32 z
    ) const -> uint64 {
        return rows[(y * side) + z];
    }

    [[nodiscard]] auto zrow(
        int32 y, int32 x
    ) const -> uint64 {
        return zrows[(y * side) + x];
    }

    [[nodiscard]] auto test(
        int32 x, int32 y, int32 z
    ) const -> bool {
        return ((row(y, z) >> x) & 1U) != 0;
    }

    auto set_row(
        int32 y, int32 z, uint64 bits
    ) -> void {
        rows[(y * side) + z] |= bits;
    }

    auto set_zrow(
        int32 y, int32 x, uint64 bits
    ) -> void {
        zrows[(y * side) + x] |= bits;
    }
};

[[nodiscard]] constexpr auto bit_row_words(
    int32 width
) -> uint32 {
    return static_cast<uint32>(width + 31) >> 5;
}

[[nodiscard]] auto occupancy_brick_count(int32 level) -> std::size_t;

auto pack_occupancy_bricks(const voxel_occupancy& solid, int32 level, std::span<uint8> out) -> void;

auto pack_grown_occupancy_bricks(const voxel_occupancy& solid, int32 level, std::span<uint8> out)
    -> void;

}  // namespace vw::content
