export module vw.asset:model.materials;

import std;

import vw.core;
import :model.identity;

export namespace vw::asset {

template <typename Value>
struct voxel_channel_view {
    Value uniform{};
    std::span<const Value> dense;
    [[nodiscard]] auto is_uniform() const -> bool {
        return dense.empty();
    }
};

// см. docs/architecture/voxels.md#воксельные-данные-и-материалы
template <typename Value>
    requires(sizeof(Value) == 1 && std::is_trivially_copyable_v<Value>)
class voxel_layer {
public:
    using page_cells = std::array<Value, voxel_page_volume>;

private:
    struct payload {
        page_cells cells;
        uint32 owners = 0;
    };

    struct arena {
        static constexpr uint32 block_pages = 8;
        uint32 owners                       = 1;
        uint32 next                         = 0;
        std::vector<std::unique_ptr<std::array<payload, block_pages>>> blocks;
        std::vector<payload*> free;

        auto take() -> payload* {
            payload* held = nullptr;
            if (!free.empty()) {
                held = free.back();
                free.pop_back();
            } else {
                const uint32 block = next / block_pages;
                if (block == blocks.size()) {
                    blocks.push_back(std::make_unique<std::array<payload, block_pages>>());
                }
                held = &(*blocks[block])[next % block_pages];
                ++next;
            }
            held->owners = 1;
            return held;
        }

        auto release(
            payload* held
        ) -> void {
            if (--held->owners == 0) {
                free.push_back(held);
            }
        }

        [[nodiscard]] auto memory_bytes() const -> uint64 {
            return sizeof(arena) +
                static_cast<uint64>(blocks.size()) * sizeof(std::array<payload, block_pages>) +
                static_cast<uint64>(blocks.capacity()) * sizeof(blocks.front()) +
                static_cast<uint64>(free.capacity()) * sizeof(payload*);
        }
    };

public:
    explicit voxel_layer(
        std::size_t page_count = 0, vec3i logical_size = {}
    )
        : page_count_{page_count}, logical_size_{logical_size} {}

    ~voxel_layer() {
        release_backing_();
    }

    voxel_layer(
        const voxel_layer& other
    )
        : page_count_(other.page_count_)
        , logical_size_(other.logical_size_)
        , entries_(other.entries_)
        , dense_(other.dense_.size(), nullptr)
        , free_(other.free_) {
        for (std::size_t i = 0; i < dense_.size(); ++i) {
            if (other.dense_[i] != nullptr) {
                dense_[i]        = backing_().take();
                dense_[i]->cells = other.dense_[i]->cells;
            }
        }
    }

    auto operator=(
        const voxel_layer& other
    ) -> voxel_layer& {
        if (this != &other) {
            *this = voxel_layer{other};
        }
        return *this;
    }

    voxel_layer(
        voxel_layer&& other
    ) noexcept
        : page_count_(other.page_count_)
        , logical_size_(other.logical_size_)
        , entries_(std::move(other.entries_))
        , dense_(std::move(other.dense_))
        , free_(std::move(other.free_))
        , writable_(std::move(other.writable_))
        , arena_(std::exchange(other.arena_, nullptr))
        , copied_pages_(other.copied_pages_) {}

    auto operator=(
        voxel_layer&& other
    ) noexcept -> voxel_layer& {
        if (this != &other) {
            release_backing_();
            page_count_   = other.page_count_;
            logical_size_ = other.logical_size_;
            entries_      = std::move(other.entries_);
            dense_        = std::move(other.dense_);
            free_         = std::move(other.free_);
            writable_     = std::move(other.writable_);
            arena_        = std::exchange(other.arena_, nullptr);
            copied_pages_ = other.copied_pages_;
        }
        return *this;
    }

    [[nodiscard]] auto fork_shared() const -> voxel_layer {
        voxel_layer result{page_count_, logical_size_};
        result.entries_ = entries_;
        result.dense_   = dense_;
        result.free_    = free_;
        result.writable_.assign(page_count_, uint8{0});
        writable_.assign(page_count_, uint8{0});
        result.arena_ = arena_;
        if (arena_ != nullptr) {
            ++arena_->owners;
            for (auto* held : dense_) {
                if (held != nullptr) {
                    ++held->owners;
                }
            }
        }
        return result;
    }

    [[nodiscard]] auto copied_pages() const -> uint64 {
        return copied_pages_;
    }

    [[nodiscard]] auto blank() const -> bool {
        return entries_.empty();
    }

    [[nodiscard]] auto get(
        std::size_t page, int32 cell
    ) const -> Value {
        if (entries_.empty()) {
            return Value{};
        }
        const uint32 entry = entries_[page];
        if ((entry & dense_flag) == 0) {
            return unpacked_(entry);
        }
        return dense_[entry & ~dense_flag]->cells[static_cast<std::size_t>(cell)];
    }

    [[nodiscard]] auto whole_page(
        std::size_t page
    ) const -> std::optional<Value> {
        if (entries_.empty()) {
            return Value{};
        }
        const uint32 entry = entries_[page];
        if ((entry & dense_flag) != 0) {
            return std::nullopt;
        }
        return unpacked_(entry);
    }

    [[nodiscard]] auto cells_of(
        std::size_t page
    ) const -> const page_cells& {
        return dense_[entries_[page] & ~dense_flag]->cells;
    }

    [[nodiscard]] auto read_page(
        std::size_t page
    ) const -> voxel_channel_view<Value> {
        if (const auto value = whole_page(page)) {
            return {*value, {}};
        }
        return {{}, cells_of(page)};
    }

    auto set(
        std::size_t page, int32 cell, Value value
    ) -> void {
        if (entries_.empty()) {
            if (value == Value{}) {
                return;
            }
            entries_.assign(page_count_, 0);
        }

        uint32& entry = entries_[page];
        if ((entry & dense_flag) == 0) {
            const Value held = unpacked_(entry);
            if (held == value) {
                return;
            }
            const uint32 slot = take_slot_();
            dense_[slot]->cells.fill(held);
            if (held != Value{}) {
                clear_padding_(page, dense_[slot]->cells);
            }
            entry = dense_flag | slot;
            if (!writable_.empty()) {
                writable_[page] = 1;
            }
        }
        const uint32 slot = entry & ~dense_flag;
        if (!writable_.empty() && writable_[page] == 0) {
            if (dense_[slot]->cells[static_cast<std::size_t>(cell)] == value) {
                return;
            }
            auto* copy  = backing_().take();
            copy->cells = dense_[slot]->cells;
            arena_->release(dense_[slot]);
            dense_[slot]    = copy;
            writable_[page] = 1;
            ++copied_pages_;
        }
        dense_[slot]->cells[static_cast<std::size_t>(cell)] = value;
    }

    auto fill_page(
        std::size_t page, Value value
    ) -> void {
        if (entries_.empty()) {
            if (value == Value{}) {
                return;
            }
            entries_.assign(page_count_, 0);
        }

        uint32& entry = entries_[page];
        if ((entry & dense_flag) != 0) {
            drop_slot_(entry & ~dense_flag);
        }
        entry = packed_(value);
    }

    auto fill(
        Value value
    ) -> void {
        release_backing_();
        entries_.clear();
        dense_.clear();
        free_.clear();
        writable_.clear();
        if (value != Value{}) {
            entries_.assign(page_count_, packed_(value));
        }
    }

    auto fold(
        vec3i logical_size
    ) -> void {
        constexpr int32 ps  = voxel_page_size;
        const int32 pages_x = (logical_size.x + ps - 1) / ps;
        const int32 pages_y = (logical_size.y + ps - 1) / ps;
        if (logical_size.x % ps == 0 && logical_size.y % ps == 0 && logical_size.z % ps == 0) {
            fold();
            return;
        }
        for (std::size_t at = 0; at < entries_.size(); ++at) {
            uint32& entry = entries_[at];
            if ((entry & dense_flag) == 0) {
                continue;
            }
            const int32 px = static_cast<int32>(at % pages_x);
            const int32 py = static_cast<int32>((at / pages_x) % pages_y);
            const int32 pz = static_cast<int32>(at / (pages_x * pages_y));
            const vec3i extent{
                std::min(ps, logical_size.x - px * ps),
                std::min(ps, logical_size.y - py * ps),
                std::min(ps, logical_size.z - pz * ps)
            };
            if (extent == vec3i{ps, ps, ps}) {
                continue;
            }
            const uint32 slot = entry & ~dense_flag;
            const auto& cells = dense_[slot]->cells;
            const Value first = cells.front();
            bool same         = true;
            for (int32 z = 0; z < extent.z && same; ++z) {
                for (int32 y = 0; y < extent.y && same; ++y) {
                    for (int32 x = 0; x < extent.x; ++x) {
                        if (cells[static_cast<std::size_t>(voxel_page_local_index(x, y, z))] !=
                            first) {
                            same = false;
                            break;
                        }
                    }
                }
            }
            if (same) {
                entry = packed_(first);
                drop_slot_(slot);
            }
        }
        fold();
    }

    auto fold() -> void {
        bool any = false;
        for (uint32& entry : entries_) {
            if ((entry & dense_flag) != 0) {
                const uint32 slot       = entry & ~dense_flag;
                const page_cells& cells = dense_[slot]->cells;
                if (std::ranges::all_of(cells, [&](Value held) { return held == cells.front(); })) {
                    entry = packed_(cells.front());
                    drop_slot_(slot);
                }
            }
            any = any || entry != 0;
        }
        if (!any) {
            fill(Value{});
        }
    }

    [[nodiscard]] auto memory_bytes() const -> uint64 {
        return static_cast<uint64>(entries_.capacity()) * sizeof(uint32) +
            static_cast<uint64>(dense_.capacity()) * sizeof(payload*) +
            static_cast<uint64>(writable_.capacity()) +
            (arena_ == nullptr ? 0 : arena_->memory_bytes()) +
            static_cast<uint64>(free_.capacity()) * sizeof(uint32);
    }
    [[nodiscard]] auto backing_identity() const -> const void* {
        return arena_;
    }
    [[nodiscard]] auto backing_capacity_bytes() const -> uint64 {
        return arena_ == nullptr ? 0 : arena_->memory_bytes();
    }
    [[nodiscard]] auto dense_active_bytes() const -> uint64 {
        return static_cast<uint64>(dense_.size() - free_.size()) * sizeof(page_cells);
    }

private:
    auto clear_padding_(
        std::size_t page, page_cells& cells
    ) -> void {
        if (logical_size_.x == 0) {
            return;
        }
        constexpr int32 ps = voxel_page_size;
        const int32 nx     = (logical_size_.x + ps - 1) / ps;
        const int32 ny     = (logical_size_.y + ps - 1) / ps;
        const vec3i extent{
            std::min(ps, logical_size_.x - static_cast<int32>(page % nx) * ps),
            std::min(ps, logical_size_.y - static_cast<int32>((page / nx) % ny) * ps),
            std::min(ps, logical_size_.z - static_cast<int32>(page / (nx * ny)) * ps)
        };
        if (extent == vec3i{ps, ps, ps}) {
            return;
        }
        for (int32 z = 0; z < ps; ++z) {
            for (int32 y = 0; y < ps; ++y) {
                const int32 from = y < extent.y && z < extent.z ? extent.x : 0;
                const auto row   = static_cast<std::size_t>(voxel_page_local_index(0, y, z));
                std::fill(cells.begin() + row + from, cells.begin() + row + ps, Value{});
            }
        }
    }

    static constexpr uint32 dense_flag = 1U << 31U;

    [[nodiscard]] static auto packed_(
        Value value
    ) -> uint32 {
        return std::bit_cast<uint8>(value);
    }

    [[nodiscard]] static auto unpacked_(
        uint32 entry
    ) -> Value {
        return std::bit_cast<Value>(static_cast<uint8>(entry));
    }

    auto backing_() -> arena& {
        if (arena_ == nullptr) {
            arena_ = new arena;
        }
        return *arena_;
    }

    auto drop_slot_(
        uint32 slot
    ) -> void {
        arena_->release(dense_[slot]);
        dense_[slot] = nullptr;
        free_.push_back(slot);
    }

    auto release_backing_() -> void {
        if (arena_ == nullptr) {
            return;
        }
        for (auto* held : dense_) {
            if (held != nullptr) {
                arena_->release(held);
            }
        }
        if (--arena_->owners == 0) {
            delete arena_;
        }
        arena_ = nullptr;
    }

    [[nodiscard]] auto take_slot_() -> uint32 {
        auto* held = backing_().take();
        if (!free_.empty()) {
            const uint32 slot = free_.back();
            free_.pop_back();
            dense_[slot] = held;
            return slot;
        }
        dense_.push_back(held);
        return static_cast<uint32>(dense_.size() - 1);
    }

    std::size_t page_count_ = 0;
    vec3i logical_size_{};
    std::vector<uint32> entries_;
    std::vector<payload*> dense_;
    std::vector<uint32> free_;
    mutable std::vector<uint8> writable_;
    arena* arena_        = nullptr;
    uint64 copied_pages_ = 0;
};

using material_layer = voxel_layer<material>;

// см. docs/architecture/voxels.md#воксельные-данные-и-материалы
using state_layer = voxel_layer<voxel_state>;

}  // namespace vw::asset
