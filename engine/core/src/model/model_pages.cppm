export module vw.core:model.pages;

import std;

import :types;
import :color.color;
import :voxel.colors;
import :voxel.catalog;
import :voxel.materials;

namespace vw::content::detail {

[[noreturn]] auto report_page_store_exhausted(uint32 requested, uint32 limit) -> void;

auto expand_page_codes(const uint8* codes, const uint8* values, uint8* out) -> void;

[[nodiscard]] auto encode_page_codes(const uint8* cells, uint8* codes, uint8* values, uint8& count)
    -> bool;

}  // namespace vw::content::detail

namespace vw::content {

export inline constexpr int32 voxel_page_size = 8;
export inline constexpr int32 voxel_page_volume =
    voxel_page_size * voxel_page_size * voxel_page_size;

export [[nodiscard]] constexpr auto voxel_page_local_index(
    int32 lx, int32 ly, int32 lz
) -> int32 {
    return lx + (ly * voxel_page_size) + (lz * voxel_page_size * voxel_page_size);
}

export [[nodiscard]] constexpr auto voxel_page_row_index(
    int32 ly, int32 lz
) -> int32 {
    return ly + (lz * voxel_page_size);
}

export inline constexpr int32 page_dictionary_capacity   = 16;
export inline constexpr int32 page_dictionary_code_bytes = voxel_page_volume / 2;

// см. docs/architecture/world.md#хранение-вокселей
export template <typename T>
    requires(sizeof(T) == 1 && std::is_trivially_copyable_v<T>)
struct page_dictionary {
    std::array<uint8, page_dictionary_code_bytes> codes{};
    std::array<T, page_dictionary_capacity> values{};
    uint8 count = 0;

    [[nodiscard]] auto at(
        std::size_t cell
    ) const -> T {
        const uint8 pair = codes[cell >> 1U];
        return values[(cell & 1U) != 0 ? (pair >> 4U) : (pair & 15U)];
    }

    auto expand(
        std::span<T, voxel_page_volume> out
    ) const -> void {
        detail::expand_page_codes(
            codes.data(),
            reinterpret_cast<const uint8*>(values.data()),
            reinterpret_cast<uint8*>(out.data())
        );
    }

    [[nodiscard]] static auto encode(
        std::span<const T, voxel_page_volume> cells, page_dictionary& out
    ) -> bool {
        return detail::encode_page_codes(
            reinterpret_cast<const uint8*>(cells.data()),
            out.codes.data(),
            reinterpret_cast<uint8*>(out.values.data()),
            out.count
        );
    }

    auto operator==(const page_dictionary&) const -> bool = default;
};

template <typename T, uint32 BlockSlots, uint32 MaxBlocks>
class page_store {
public:
    using slot_type = T;

    static constexpr uint32 block_slots = BlockSlots;
    static constexpr uint32 max_blocks  = MaxBlocks;
    static constexpr uint32 capacity    = BlockSlots * MaxBlocks;
    static constexpr uint32 slot_bytes  = static_cast<uint32>(sizeof(T));

    page_store() = default;

    [[nodiscard]] auto alloc() -> uint32 {
        if (!free_indices_.empty()) {
            const uint32 index = free_indices_.back();
            free_indices_.pop_back();
            reference_(index) = 1;
            return index;
        }

        const uint32 index = next_index_++;
        ensure_capacity_(index);
        reference_(index) = 1;
        return index;
    }

    auto free(
        uint32 index
    ) -> void {
        if (--reference_(index) == 0) {
            free_indices_.push_back(index);
        }
    }

    auto retain_batch(
        std::span<const uint32> indices
    ) -> void {
        for (const uint32 index : indices) {
            ++reference_(index);
        }
    }

    [[nodiscard]] auto alloc_batch(
        uint32 count
    ) -> std::vector<uint32> {
        std::vector<uint32> result;
        result.reserve(count);

        const uint32 reused = std::min(count, static_cast<uint32>(free_indices_.size()));
        const uint32 fresh  = count - reused;

        const uint32 bump_start = next_index_;
        for (uint32 i = 0; i < fresh; ++i) {
            result.push_back(bump_start + i);
        }
        next_index_ = bump_start + fresh;
        if (fresh > 0) {
            ensure_capacity_(next_index_ - 1);
        }

        for (uint32 i = 0; i < reused; ++i) {
            result.push_back(free_indices_.back());
            free_indices_.pop_back();
        }

        for (const uint32 index : result) {
            reference_(index) = 1;
        }
        return result;
    }

    auto free_batch(
        std::span<const uint32> indices
    ) -> void {
        free_indices_.reserve(free_indices_.size() + indices.size());
        for (const uint32 index : indices) {
            free(index);
        }
    }

    [[nodiscard]] auto get(
        uint32 index
    ) -> T& {
        return (*blocks_[index / block_slots])[index % block_slots];
    }

    [[nodiscard]] auto get(
        uint32 index
    ) const -> const T& {
        return (*blocks_[index / block_slots])[index % block_slots];
    }

    [[nodiscard]] auto allocated_count() const -> uint32 {
        return next_index_ - static_cast<uint32>(free_indices_.size());
    }

    [[nodiscard]] auto free_count() const -> uint32 {
        return static_cast<uint32>(free_indices_.size());
    }
    [[nodiscard]] auto allocated_bytes() const -> std::size_t {
        return static_cast<std::size_t>(allocated_block_count_) * block_slots * sizeof(T);
    }
    [[nodiscard]] auto metadata_bytes() const -> std::size_t {
        return sizeof(page_store) +
            static_cast<std::size_t>(allocated_block_count_) * block_slots * sizeof(uint32) +
            free_indices_.capacity() * sizeof(uint32);
    }

private:
    auto ensure_capacity_(
        uint32 index
    ) -> void {
        if (index >= capacity) {
            detail::report_page_store_exhausted(index + 1, capacity);
        }

        const uint32 block_index = index / block_slots;
        while (allocated_block_count_ <= block_index) {
            blocks_[allocated_block_count_] = std::make_unique<std::array<T, block_slots>>();
            references_[allocated_block_count_] =
                std::make_unique<std::array<uint32, block_slots>>();
            ++allocated_block_count_;
        }
    }

    auto reference_(
        uint32 index
    ) -> uint32& {
        return (*references_[index / block_slots])[index % block_slots];
    }

    std::array<std::unique_ptr<std::array<T, block_slots>>, max_blocks> blocks_{};
    std::array<std::unique_ptr<std::array<uint32, block_slots>>, max_blocks> references_{};
    uint32 allocated_block_count_ = 0;
    std::vector<uint32> free_indices_;
    uint32 next_index_ = 0;
};

class page_pool final {
public:
    using page_type                    = std::array<color_id, voxel_page_volume>;
    using coded_type                   = page_dictionary<color_id>;
    using dense_store                  = page_store<page_type, 4096, 1280>;
    using coded_store                  = page_store<coded_type, 4096, 1280>;
    static constexpr uint32 block_size = dense_store::block_slots;
    static constexpr uint32 max_blocks = dense_store::max_blocks;
    [[nodiscard]] auto alloc_dense() -> uint32 {
        return dense_.alloc();
    }
    auto free_dense(
        uint32 index
    ) -> void {
        dense_.free(index);
    }
    [[nodiscard]] auto alloc_dense_batch(
        uint32 count
    ) -> std::vector<uint32> {
        return dense_.alloc_batch(count);
    }
    auto free_dense_batch(
        std::span<const uint32> indices
    ) -> void {
        dense_.free_batch(indices);
    }
    auto retain_dense_batch(
        std::span<const uint32> indices
    ) -> void {
        dense_.retain_batch(indices);
    }
    [[nodiscard]] auto get_dense(
        uint32 index
    ) -> page_type& {
        return dense_.get(index);
    }
    [[nodiscard]] auto get_dense(
        uint32 index
    ) const -> const page_type& {
        return dense_.get(index);
    }
    [[nodiscard]] auto alloc_coded() -> uint32 {
        return coded_.alloc();
    }
    auto free_coded(
        uint32 index
    ) -> void {
        coded_.free(index);
    }
    auto free_coded_batch(
        std::span<const uint32> indices
    ) -> void {
        coded_.free_batch(indices);
    }
    auto retain_coded_batch(
        std::span<const uint32> indices
    ) -> void {
        coded_.retain_batch(indices);
    }
    [[nodiscard]] auto get_coded(
        uint32 index
    ) -> coded_type& {
        return coded_.get(index);
    }
    [[nodiscard]] auto get_coded(
        uint32 index
    ) const -> const coded_type& {
        return coded_.get(index);
    }
    [[nodiscard]] auto dense_count() const -> uint32 {
        return dense_.allocated_count();
    }
    [[nodiscard]] auto coded_count() const -> uint32 {
        return coded_.allocated_count();
    }
    [[nodiscard]] auto allocated_count() const -> uint32 {
        return dense_count() + coded_count();
    }
    [[nodiscard]] auto free_count() const -> uint32 {
        return dense_.free_count() + coded_.free_count();
    }
    [[nodiscard]] auto bytes_reserved() const -> std::size_t {
        return (std::size_t{dense_.allocated_count() + dense_.free_count()} *
                dense_store::slot_bytes) +
            (std::size_t{coded_.allocated_count() + coded_.free_count()} * coded_store::slot_bytes);
    }
    [[nodiscard]] auto allocated_bytes() const -> std::size_t {
        return dense_.allocated_bytes() + coded_.allocated_bytes();
    }
    [[nodiscard]] auto metadata_bytes() const -> std::size_t {
        return sizeof(page_pool) - sizeof(dense_store) - sizeof(coded_store) +
            dense_.metadata_bytes() + coded_.metadata_bytes();
    }

private:
    dense_store dense_;
    coded_store coded_;
};

enum class page_mode : uint8 {
    empty   = 0,
    uniform = 1,
    dense   = 2,
    coded   = 3,
};

export enum class model_fill : uint8 { mixed = 0, air = 1, solid = 2 };

export struct emitting_voxel {
    uint8 x     = 0;
    uint8 y     = 0;
    uint8 z     = 0;
    uint8 level = 0;
    color_id color{};

    auto operator==(const emitting_voxel&) const -> bool = default;
};

struct page_entry {
    static constexpr uint32 mode_bits  = 2;
    static constexpr uint32 slot_limit = 1U << (32 - mode_bits);
    uint32 data                        = 0;
    [[nodiscard]] auto mode() const -> page_mode {
        return static_cast<page_mode>(data & 3U);
    }
    [[nodiscard]] auto fill_color() const -> color_id {
        return color_id{static_cast<uint8>((data >> mode_bits) & 255U)};
    }
    [[nodiscard]] auto dense_slot() const -> uint32 {
        return data >> mode_bits;
    }
    [[nodiscard]] static auto make_empty() -> page_entry {
        return {};
    }
    [[nodiscard]] static auto make_uniform(
        color_id value
    ) -> page_entry {
        return value.is_empty() ?
            make_empty() :
            page_entry{1U | (static_cast<uint32>(value.value) << mode_bits)};
    }
    [[nodiscard]] static auto make_dense(
        uint32 slot
    ) -> page_entry {
        return {2U | (slot << mode_bits)};
    }
    [[nodiscard]] static auto make_coded(
        uint32 slot
    ) -> page_entry {
        return {3U | (slot << mode_bits)};
    }
};
static_assert(page_pool::dense_store::capacity <= page_entry::slot_limit);
static_assert(page_pool::coded_store::capacity <= page_entry::slot_limit);

namespace detail {
[[nodiscard]] inline auto color_row_bits(
    const color_id* cells
) -> uint32 {
    static_assert(sizeof(color_id) == 1);
    uint64 row = 0;
    std::memcpy(&row, cells, sizeof(row));
    row |= row >> 4;
    row |= row >> 2;
    row |= row >> 1;
    row &= 0x0101010101010101ULL;
    return static_cast<uint32>((row * 0x0102040810204080ULL) >> 56);
}
}  // namespace detail

class page_view {
public:
    page_view() = default;
    explicit page_view(
        const page_pool::page_type& dense
    )
        : dense_{&dense} {}
    explicit page_view(
        const page_pool::coded_type& coded
    )
        : coded_{&coded} {}
    [[nodiscard]] auto valid() const -> bool {
        return dense_ != nullptr || coded_ != nullptr;
    }
    [[nodiscard]] auto is_coded() const -> bool {
        return coded_ != nullptr;
    }
    [[nodiscard]] auto color_at(
        int32 x, int32 y, int32 z
    ) const -> color_id {
        const auto cell = static_cast<std::size_t>(voxel_page_local_index(x, y, z));
        return coded_ != nullptr ? coded_->at(cell) : (*dense_)[cell];
    }
    [[nodiscard]] auto cells() const -> std::span<const color_id, voxel_page_volume> {
        return *dense_;
    }
    [[nodiscard]] auto row_bits(
        int32 y, int32 z
    ) const -> uint32 {
        return detail::color_row_bits(dense_->data() + voxel_page_local_index(0, y, z));
    }

private:
    const page_pool::page_type* dense_  = nullptr;
    const page_pool::coded_type* coded_ = nullptr;
};

}  // namespace vw::content
