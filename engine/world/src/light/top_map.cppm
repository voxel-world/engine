export module vw.world.content:light.top_map;

import std;

import vw.core;
import :storage.format;

export namespace vw::content {

// см. docs/architecture/world.md#свет-мира
class top_map {
public:
    static constexpr int32 side  = voxel_occupancy::side;
    static constexpr int32 cells = side * side;
    static constexpr int32 none  = std::numeric_limits<int16>::min();
    static constexpr int32 shut  = std::numeric_limits<int16>::max();

    top_map();
    explicit top_map(int32 level);

    [[nodiscard]] auto at(
        int32 x, int32 z
    ) const -> int32 {
        return tops_[static_cast<std::size_t>((z * side) + x)];
    }

    auto set(int32 x, int32 z, int32 level) -> void;
    auto cover(int32 chunk_y, const voxel_occupancy& voxels) -> void;
    auto cover_all(int32 chunk_y) -> void;
    auto settle() -> void;

    [[nodiscard]] auto low() const -> int32 {
        return low_;
    }

    [[nodiscard]] auto high() const -> int32 {
        return high_;
    }

    [[nodiscard]] auto is_closed() const -> bool {
        return low_ != none;
    }

    [[nodiscard]] auto unresolved() const -> const level_set& {
        return unresolved_;
    }

    auto set_unresolved(int32 chunk_y) -> void;
    auto set_resolved(int32 chunk_y) -> void;

    auto operator==(const top_map&) const -> bool = default;

private:
    std::array<int16, cells> tops_{};
    int32 low_  = none;
    int32 high_ = none;
    level_set unresolved_;
};

using top_map_ptr = std::shared_ptr<const top_map>;

[[nodiscard]] auto encode_top_map(const top_map& tops)
    -> std::expected<std::vector<uint8>, store_error>;
[[nodiscard]] auto decode_top_map(std::span<const uint8> bytes)
    -> std::expected<top_map, store_error>;

}  // namespace vw::content
