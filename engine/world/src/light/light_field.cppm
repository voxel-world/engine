export module vw.world.content:light.field;

import std;

import vw.core;

export namespace vw::content {

class light_field {
public:
    static constexpr int32 side        = voxel_occupancy::side;
    static constexpr int32 page        = 8;
    static constexpr int32 pages_side  = side / page;
    static constexpr int32 page_count  = pages_side * pages_side * pages_side;
    static constexpr int32 page_voxels = page * page * page;
    static constexpr int32 page_bytes  = page_voxels;
    static constexpr uint8 max_level   = light_range_max;

    using page_type = std::array<uint8, page_bytes>;

    light_field() = default;
    explicit light_field(uint8 level);

    light_field(std::vector<uint16> table, std::vector<page_type> pages);

    [[nodiscard]] auto level_at(
        int32 x, int32 y, int32 z
    ) const -> uint8 {
        if (table_.empty()) {
            return uniform_;
        }

        const uint16 entry = table_[static_cast<std::size_t>(page_of(x, y, z))];
        if (!is_mixed(entry)) {
            return static_cast<uint8>(entry >> 1);
        }
        return unpack(pages_[entry >> 1], local_of(x, y, z));
    }

    [[nodiscard]] auto level_at(
        vec3i pos
    ) const -> uint8 {
        return level_at(pos.x, pos.y, pos.z);
    }

    auto set(int32 x, int32 y, int32 z, uint8 level) -> void;

    auto set(
        vec3i pos, uint8 level
    ) -> void {
        set(pos.x, pos.y, pos.z, level);
    }

    auto settle() -> void;

    [[nodiscard]] auto is_uniform() const -> bool {
        return table_.empty();
    }

    [[nodiscard]] auto uniform_level() const -> uint8 {
        return uniform_;
    }

    [[nodiscard]] auto memory_bytes() const -> uint64 {
        return (table_.capacity() * sizeof(uint16)) + (pages_.capacity() * sizeof(page_type)) +
            ((free_.capacity() + touched_.capacity()) * sizeof(uint16));
    }

    [[nodiscard]] auto page_entry(
        int32 index
    ) const -> uint16 {
        if (table_.empty()) {
            return static_cast<uint16>(uniform_ << 1);
        }
        return table_[static_cast<std::size_t>(index)];
    }

    [[nodiscard]] auto mixed_page(
        uint16 entry
    ) const -> const page_type& {
        return pages_[entry >> 1];
    }

    [[nodiscard]] auto mixed_pages() const -> int32 {
        return static_cast<int32>(pages_.size() - free_.size());
    }

    [[nodiscard]] auto revision() const -> uint64 {
        return revision_;
    }

    [[nodiscard]] auto bytes() const -> std::size_t {
        return (table_.size() * sizeof(uint16)) + (pages_.size() * sizeof(page_type));
    }

    [[nodiscard]] static constexpr auto is_mixed(
        uint16 entry
    ) -> bool {
        return (entry & 1U) != 0;
    }

    [[nodiscard]] static constexpr auto page_index(
        int32 px, int32 py, int32 pz
    ) -> int32 {
        return px + (py * pages_side) + (pz * pages_side * pages_side);
    }

    [[nodiscard]] static constexpr auto page_of(
        int32 x, int32 y, int32 z
    ) -> int32 {
        return page_index(x / page, y / page, z / page);
    }

    [[nodiscard]] static constexpr auto local_of(
        int32 x, int32 y, int32 z
    ) -> int32 {
        return (x % page) + ((y % page) * page) + ((z % page) * page * page);
    }

    [[nodiscard]] static constexpr auto unpack(
        const page_type& packed, int32 at
    ) -> uint8 {
        return packed[static_cast<std::size_t>(at)];
    }

    static constexpr auto pack(
        page_type& packed, int32 at, uint8 level
    ) -> void {
        packed[static_cast<std::size_t>(at)] = level;
    }

    auto operator==(const light_field& other) const -> bool;

private:
    auto spread_table_() -> void;
    [[nodiscard]] auto take_page_(uint8 level) -> uint16;
    [[nodiscard]] static auto next_revision_() -> uint64;

    uint8 uniform_ = 0;
    std::vector<uint16> table_;
    std::vector<page_type> pages_;
    std::vector<uint16> free_;
    std::vector<uint16> touched_;
    uint64 revision_ = next_revision_();
};

}  // namespace vw::content
