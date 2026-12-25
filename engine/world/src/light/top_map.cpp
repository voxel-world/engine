module vw.world.content;

import std;
import vw.core;
import :storage.bytes;

namespace vw::content {

namespace {

constexpr uint64 top_map_limit = 64ULL * 1024ULL;

auto fold_sign(
    uint16 delta
) -> uint16 {
    return static_cast<uint16>((delta << 1U) ^ ((delta & 0x8000U) != 0U ? 0xFFFFU : 0U));
}

auto unfold_sign(
    uint16 folded
) -> uint16 {
    return static_cast<uint16>((folded >> 1U) ^ ((folded & 1U) != 0U ? 0xFFFFU : 0U));
}

auto predicted(
    const top_map& tops, int32 x, int32 z
) -> uint16 {
    if (x > 0) {
        return static_cast<uint16>(tops.at(x - 1, z));
    }
    return z > 0 ? static_cast<uint16>(tops.at(0, z - 1)) : uint16{0};
}

}  // namespace

top_map::top_map() {
    tops_.fill(static_cast<int16>(none));
}

top_map::top_map(
    int32 level
)
    : low_{level}, high_{level} {
    tops_.fill(static_cast<int16>(level));
}

auto top_map::set(
    int32 x, int32 z, int32 level
) -> void {
    tops_[static_cast<std::size_t>((z * side) + x)] = static_cast<int16>(level);
}

auto top_map::cover(
    int32 chunk_y, const voxel_occupancy& voxels
) -> void {
    const int32 base = chunk_y * side;
    for (int32 z = 0; z < side; ++z) {
        uint64 left = ~uint64{0};
        for (int32 y = side - 1; y >= 0 && left != 0; --y) {
            const uint64 row = voxels.row(y, z);
            for (uint64 hit = row & left; hit != 0; hit &= hit - 1) {
                const int32 x = std::countr_zero(hit);
                if (at(x, z) < base + y) {
                    set(x, z, base + y);
                }
            }
            left &= ~row;
        }
    }
    settle();
}

auto top_map::cover_all(
    int32 chunk_y
) -> void {
    const auto ceiling = static_cast<int16>((chunk_y * side) + side - 1);
    for (int16& top : tops_) {
        top = std::max(top, ceiling);
    }
    settle();
}

auto top_map::settle() -> void {
    const auto [least, most] = std::ranges::minmax(tops_);
    low_                     = least;
    high_                    = most;
}

auto top_map::set_unresolved(
    int32 chunk_y
) -> void {
    unresolved_.set(chunk_y);
}

auto top_map::set_resolved(
    int32 chunk_y
) -> void {
    unresolved_.clear(chunk_y);
}

auto encode_top_map(
    const top_map& tops
) -> std::expected<std::vector<uint8>, store_error> {
    std::array<uint8, top_map::cells> low{};
    std::array<uint8, top_map::cells> high{};
    for (int32 z = 0; z < top_map::side; ++z) {
        for (int32 x = 0; x < top_map::side; ++x) {
            const auto here = static_cast<uint16>(tops.at(x, z));
            const auto code =
                fold_sign(static_cast<uint16>(here - predicted(tops, x, z)));
            const auto cell = static_cast<std::size_t>((z * top_map::side) + x);
            low[cell]       = static_cast<uint8>(code & 0xFFU);
            high[cell]      = static_cast<uint8>(code >> 8U);
        }
    }
    detail::byte_writer out;
    out.put_u8(static_cast<uint8>(tops.unresolved().count()));
    tops.unresolved().for_each([&](int32 level) {
        out.put_u8(static_cast<uint8>(level - world_chunk_min_y));
    });
    out.put_bytes(low);
    out.put_bytes(high);
    auto packed = compress::compress_bytes(std::move(out).take());
    if (!packed) {
        return std::unexpected(store_error::compression);
    }
    return std::move(*packed);
}

auto decode_top_map(
    std::span<const uint8> bytes
) -> std::expected<top_map, store_error> {
    const auto plain = compress::decompress_bytes(bytes, top_map_limit);
    if (!plain) {
        return std::unexpected(store_error::compression);
    }
    detail::byte_reader in{*plain};
    top_map tops;
    const uint8 count = in.u8();
    for (uint8 i = 0; i < count; ++i) {
        tops.set_unresolved(static_cast<int32>(in.u8()) + world_chunk_min_y);
    }
    const auto low  = in.bytes(top_map::cells);
    const auto high = in.bytes(top_map::cells);
    if (in.failed() || !in.done()) {
        return std::unexpected(store_error::malformed);
    }
    for (int32 z = 0; z < top_map::side; ++z) {
        for (int32 x = 0; x < top_map::side; ++x) {
            const auto cell = static_cast<std::size_t>((z * top_map::side) + x);
            const auto code = static_cast<uint16>(low[cell] | (high[cell] << 8U));
            const auto here = static_cast<uint16>(predicted(tops, x, z) + unfold_sign(code));
            tops.set(x, z, static_cast<int16>(here));
        }
    }
    tops.settle();
    return tops;
}

}  // namespace vw::content
