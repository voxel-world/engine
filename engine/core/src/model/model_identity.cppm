export module vw.core:model.identity;

import std;

import :types;
import :color.color;
import :voxel.colors;
import :voxel.catalog;
import :voxel.materials;

namespace vw::content::detail {

[[noreturn]] auto report_page_store_exhausted(uint32 requested, uint32 limit) -> void;

}  // namespace vw::content::detail

export namespace vw::content {

struct model_identity {
    static constexpr uint32 invalid_index = std::numeric_limits<uint32>::max();

    uint32 index      = invalid_index;
    uint32 generation = 0;

    [[nodiscard]] auto operator==(
        const model_identity& other
    ) const -> bool {
        return index == other.index && generation == other.generation;
    }

    [[nodiscard]] auto operator!=(
        const model_identity& other
    ) const -> bool {
        return !(*this == other);
    }

    [[nodiscard]] auto is_valid() const -> bool {
        return index != invalid_index;
    }
};

inline constexpr auto invalid_model_identity = model_identity{};

class model_identity_pool final {
public:
    static constexpr std::size_t default_capacity = 1024;

    explicit model_identity_pool(std::size_t capacity = default_capacity);

    [[nodiscard]] auto create() -> model_identity;
    [[nodiscard]] auto next_generation(model_identity id) -> model_identity;
    [[nodiscard]] auto has(model_identity id) const -> bool;

    auto destroy(model_identity id) -> void;

private:
    [[nodiscard]] auto has_unlocked_(
        model_identity id
    ) const -> bool {
        return id.index != model_identity::invalid_index && id.index < generations_.size() &&
            generations_[id.index] == id.generation;
    }

    mutable std::mutex mutex_;
    std::vector<uint32> generations_;
    std::vector<uint32> free_indices_;
};

inline constexpr int32 voxel_page_size   = 8;
inline constexpr int32 voxel_page_volume = voxel_page_size * voxel_page_size * voxel_page_size;

[[nodiscard]] constexpr auto voxel_page_local_index(
    int32 lx, int32 ly, int32 lz
) -> int32 {
    return lx + (ly * voxel_page_size) + (lz * voxel_page_size * voxel_page_size);
}

[[nodiscard]] constexpr auto voxel_page_row_index(
    int32 ly, int32 lz
) -> int32 {
    return ly + (lz * voxel_page_size);
}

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
    using dense_store                  = page_store<page_type, 4096, 1280>;
    static constexpr uint32 block_size = dense_store::block_slots;
    static constexpr uint32 max_blocks = dense_store::max_blocks;
    [[nodiscard]] auto alloc_dense() -> uint32 {
        const std::scoped_lock lock(mutex_);
        return dense_.alloc();
    }
    auto free_dense(
        uint32 index
    ) -> void {
        const std::scoped_lock lock(mutex_);
        dense_.free(index);
    }
    [[nodiscard]] auto alloc_dense_batch(
        uint32 count
    ) -> std::vector<uint32> {
        const std::scoped_lock lock(mutex_);
        return dense_.alloc_batch(count);
    }
    auto free_dense_batch(
        std::span<const uint32> indices
    ) -> void {
        const std::scoped_lock lock(mutex_);
        dense_.free_batch(indices);
    }
    auto retain_dense_batch(
        std::span<const uint32> indices
    ) -> void {
        const std::scoped_lock lock(mutex_);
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
    [[nodiscard]] auto dense_count() const -> uint32 {
        const std::scoped_lock lock(mutex_);
        return dense_.allocated_count();
    }
    [[nodiscard]] auto allocated_count() const -> uint32 {
        return dense_count();
    }
    [[nodiscard]] auto free_count() const -> uint32 {
        const std::scoped_lock lock(mutex_);
        return dense_.free_count();
    }
    [[nodiscard]] auto bytes_reserved() const -> std::size_t {
        const std::scoped_lock lock(mutex_);
        return std::size_t{dense_.allocated_count() + dense_.free_count()} *
            dense_store::slot_bytes;
    }
    [[nodiscard]] auto allocated_bytes() const -> std::size_t {
        const std::scoped_lock lock(mutex_);
        return dense_.allocated_bytes();
    }
    [[nodiscard]] auto metadata_bytes() const -> std::size_t {
        const std::scoped_lock lock(mutex_);
        return sizeof(page_pool) - sizeof(dense_store) + dense_.metadata_bytes();
    }

private:
    mutable std::mutex mutex_;
    dense_store dense_;
};

enum class page_mode : uint8 {
    empty   = 0,
    uniform = 1,
    dense   = 2,
};

enum class model_fill : uint8 { mixed = 0, air = 1, solid = 2 };

struct emitting_voxel {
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
};
static_assert(page_pool::dense_store::capacity <= page_entry::slot_limit);

class page_view {
public:
    page_view() = default;
    explicit page_view(
        const page_pool::page_type& dense
    )
        : dense_{&dense} {}
    [[nodiscard]] auto valid() const -> bool {
        return dense_ != nullptr;
    }
    [[nodiscard]] auto color_at(
        int32 x, int32 y, int32 z
    ) const -> color_id {
        return (*dense_)[static_cast<std::size_t>(voxel_page_local_index(x, y, z))];
    }
    [[nodiscard]] auto cells() const -> std::span<const color_id, voxel_page_volume> {
        return *dense_;
    }
    [[nodiscard]] auto row_bits(
        int32 y, int32 z
    ) const -> uint32 {
        static_assert(sizeof(color_id) == 1);
        uint64 row = 0;
        std::memcpy(
            &row, &(*dense_)[static_cast<std::size_t>(voxel_page_local_index(0, y, z))], sizeof(row)
        );
        row |= row >> 4;
        row |= row >> 2;
        row |= row >> 1;
        row &= 0x0101010101010101ULL;
        return static_cast<uint32>((row * 0x0102040810204080ULL) >> 56);
    }

private:
    const page_pool::page_type* dense_ = nullptr;
};

}  // namespace vw::content
export template <>
struct std::hash<vw::content::model_identity> {
    auto operator()(
        const vw::content::model_identity& id
    ) const noexcept -> std::size_t {
        std::size_t x = (std::size_t{id.generation} << 32) | std::size_t{id.index};

        x += 0x9e3779b97f4a7c15ULL;
        x = (x ^ (x >> 30)) * 0xbf58476d1ce4e5b9ULL;
        x = (x ^ (x >> 27)) * 0x94d049bb133111ebULL;
        x = x ^ (x >> 31);

        return x;
    }
};
