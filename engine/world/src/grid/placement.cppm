export module vw.world:grid.placement;

import :grid.coord_map;

import std;
import vw.core;
import vw.world.content;
import :ecs;
import :physics;

export namespace vw::ecs {

enum class placement_error : uint8 {
    invalid_owner,
    invalid_footprint,
    missing_collider,
    unknown_column,
    terrain_conflict,
    placement_conflict,
    cover_conflict,
    no_support,
};

enum class placement_conflict_reason : uint8 { terrain };

struct placement_conflict {
    entity owner;
    vec3i cell{};
    placement_conflict_reason reason = placement_conflict_reason::terrain;
};

struct placement_probe {
    entity owner    = invalid_entity;
    int32 open_side = 64;
};

struct cover_entry {
    vec3i support;
    uint8 form = 0;
};

class cover_read_view {
public:
    cover_read_view() = default;

    [[nodiscard]] auto empty() const -> bool {
        return packed_.empty();
    }
    [[nodiscard]] auto size() const -> uint32 {
        return static_cast<uint32>(packed_.size());
    }
    [[nodiscard]] auto revision() const -> uint64 {
        return revision_;
    }
    [[nodiscard]] auto look_revision() const -> uint64 {
        return look_revision_;
    }

    template <typename F>
    auto for_each(
        F&& each
    ) const -> void {
        for (const uint32 packed : packed_) {
            each(
                cover_entry{
                    .support =
                        {static_cast<int32>((packed >> 8) & 255U),
                         static_cast<int32>((packed >> 16) & 255U),
                         static_cast<int32>((packed >> 24) & 255U)},
                    .form = static_cast<uint8>(packed & 255U)
                }
            );
        }
    }

private:
    friend class placement_index;
    cover_read_view(
        std::span<const uint32> packed, uint64 revision, uint64 look_revision
    )
        : packed_{packed}, revision_{revision}, look_revision_{look_revision} {}
    std::span<const uint32> packed_;
    uint64 revision_      = 0;
    uint64 look_revision_ = 0;
};

class placement_index {
public:
    placement_index()                                          = default;
    placement_index(const placement_index&)                    = delete;
    auto operator=(const placement_index&) -> placement_index& = delete;
    placement_index(placement_index&&)                         = delete;
    auto operator=(placement_index&&) -> placement_index&      = delete;

    [[nodiscard]] inline auto probe(
        vec3i cell
    ) const -> placement_probe {
        if (chunks_.size() == 0) {
            return {};
        }
        const vec3i coord{cell.x >> 6, cell.y >> 6, cell.z >> 6};
        if (cached_revision_ != revision_ || cached_coord_ != coord) {
            const auto* chunk = chunks_.find(coord);
            cached_           = chunk != nullptr ? chunk->get() : nullptr;
            cached_coord_     = coord;
            cached_revision_  = revision_;
        }
        const auto* held = cached_;
        if (held == nullptr) {
            return {};
        }
        const uint16 slot = held->directory[page_of_(cell)];
        if (slot == missing_page) {
            return {.open_side = 8};
        }
        const auto& page  = held->pages[slot];
        const uint32 bit  = bit_of_(cell);
        const uint64 mask = uint64{1} << (bit & 63U);
        if ((page.occupied[bit >> 6] & mask) == 0) {
            return {.open_side = 1};
        }
        return {.owner = page.owners[rank_(page, bit)], .open_side = 1};
    }

    [[nodiscard]] inline auto at(
        vec3i cell
    ) const -> entity {
        return probe(cell).owner;
    }

    [[nodiscard]] auto reserve(const physics::cell_box& cells, entity owner) -> bool;
    auto erase(const physics::cell_box& cells, entity owner) -> void;
    auto owners_in(vec3i coord, std::vector<entity>& owners) const -> void;
    [[nodiscard]] auto chunk_count() const -> uint32 {
        return chunks_.size();
    }
    [[nodiscard]] auto page_count() const -> uint32;

    [[nodiscard]] auto cover_at(
        vec3i occupied_cell
    ) const -> uint8 {
        if (occupied_cell.y == std::numeric_limits<int32>::min()) {
            return 0;
        }
        const vec3i support = occupied_cell - vec3i{0, 1, 0};
        const auto* held    = find_cover_chunk_({support.x >> 6, support.y >> 6, support.z >> 6});
        if (held == nullptr) {
            return 0;
        }
        const uint32 key = cover_key_({support.x & 63, support.y & 63, support.z & 63});
        const auto found = std::ranges::lower_bound(held->packed, key);
        return found != held->packed.end() && (*found & 0xFFFFFF00U) == key ?
            static_cast<uint8>(*found & 255U) :
            0;
    }
    [[nodiscard]] auto read_cover(
        vec3i support_chunk
    ) const -> cover_read_view {
        const auto* held = find_cover_chunk_(support_chunk);
        return held != nullptr ?
            cover_read_view{held->packed, held->revision, held->look_revision} :
            cover_read_view{};
    }
    auto set_cover(vec3i occupied_cell, uint8 form) -> bool;
    auto touch_cover_look(vec3i support_chunk) -> void;
    auto replace_cover(vec3i support_chunk, std::span<const cover_entry> entries)
        -> std::expected<bool, placement_error>;
    auto erase_cover_column(vec2i column) -> void;
    auto erase_cover_chunk(vec3i coord) -> void;
    [[nodiscard]] auto cover_count() const -> uint64 {
        return cover_count_;
    }
    [[nodiscard]] auto cover_revision() const -> uint64 {
        return cover_mutation_;
    }
    [[nodiscard]] auto cover_chunk_count() const -> uint32 {
        return cover_chunks_.size();
    }

private:
    static constexpr uint16 missing_page = std::numeric_limits<uint16>::max();

    struct page {
        std::array<uint64, 8> occupied{};
        std::vector<entity> owners;
    };

    struct chunk_pages {
        std::array<uint16, 512> directory;
        std::vector<page> pages;

        chunk_pages() {
            directory.fill(missing_page);
        }
    };

    struct cover_chunk {
        std::vector<uint32> packed;
        uint64 revision      = 0;
        uint64 look_revision = 0;
    };

    [[nodiscard]] static constexpr auto cover_key_(
        vec3i local
    ) -> uint32 {
        return (static_cast<uint32>(local.x) << 8) | (static_cast<uint32>(local.y) << 16) |
            (static_cast<uint32>(local.z) << 24);
    }
    [[nodiscard]] auto find_cover_chunk_(
        vec3i coord
    ) const -> const cover_chunk* {
        if (cover_chunks_.size() == 0) {
            return nullptr;
        }
        if (cover_cached_revision_ != cover_mutation_ || cover_cached_coord_ != coord) {
            const auto* found      = cover_chunks_.find(coord);
            cover_cached_          = found != nullptr ? found->get() : nullptr;
            cover_cached_coord_    = coord;
            cover_cached_revision_ = cover_mutation_;
        }
        return cover_cached_;
    }
    auto invalidate_cover_() -> void {
        ++cover_mutation_;
        cover_cached_          = nullptr;
        cover_cached_revision_ = 0;
    }
    auto ensure_cover_chunk_(vec3i coord) -> cover_chunk&;
    auto erase_cover_chunk_(vec3i coord) -> void;

    [[nodiscard]] static constexpr auto page_of_(
        vec3i cell
    ) -> uint32 {
        return static_cast<uint32>(
            ((cell.x & 63) >> 3) | (((cell.z & 63) >> 3) << 3) | (((cell.y & 63) >> 3) << 6)
        );
    }
    [[nodiscard]] static constexpr auto bit_of_(
        vec3i cell
    ) -> uint32 {
        return static_cast<uint32>((cell.x & 7) | ((cell.z & 7) << 3) | ((cell.y & 7) << 6));
    }
    [[nodiscard]] static inline auto rank_(
        const page& held, uint32 bit
    ) -> uint32 {
        uint32 rank = 0;
        for (uint32 word = 0; word < (bit >> 6); ++word) {
            rank += static_cast<uint32>(std::popcount(held.occupied[word]));
        }
        return rank +
            static_cast<uint32>(
                   std::popcount(held.occupied[bit >> 6] & ((uint64{1} << (bit & 63U)) - 1))
            );
    }
    auto put_(vec3i cell, entity owner) -> void;
    auto erase_(vec3i cell, entity owner) -> void;
    auto invalidate_() -> void {
        ++revision_;
        cached_          = nullptr;
        cached_revision_ = 0;
    }

    coord_map<vec3i, std::unique_ptr<chunk_pages>> chunks_;
    uint64 revision_                = 1;
    mutable uint64 cached_revision_ = 0;
    mutable vec3i cached_coord_{};
    mutable const chunk_pages* cached_ = nullptr;
    coord_map<vec3i, std::unique_ptr<cover_chunk>> cover_chunks_;
    coord_map<vec2i, std::vector<int32>> cover_columns_;
    uint64 cover_count_                   = 0;
    uint64 cover_mutation_                = 1;
    mutable uint64 cover_cached_revision_ = 0;
    mutable vec3i cover_cached_coord_{};
    mutable const cover_chunk* cover_cached_ = nullptr;
};

struct fixture_entry final {
    entity owner;
    physics::cell_box cells;
    std::vector<physics::oriented_box> boxes;
    vec3f low{};
    vec3f high{};
    vec3i under_low{};
    vec3i under_high{};
    physics::layer_mask layer = 0;
    std::vector<physics::body_id> bodies;
};

}  // namespace vw::ecs
