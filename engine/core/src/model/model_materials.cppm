export module vw.core:model.materials;

import std;

import :types;
import :vector;
import :voxel.colors;
import :voxel.catalog;
import :voxel.materials;
import :model.pages;

namespace vw::content {

export template <typename Value>
struct voxel_channel_view {
    Value uniform{};
    std::span<const Value> dense;
    const page_dictionary<Value>* coded = nullptr;

    [[nodiscard]] auto is_uniform() const -> bool {
        return dense.empty() && coded == nullptr;
    }
    [[nodiscard]] auto at(
        std::size_t cell
    ) const -> Value {
        if (coded != nullptr) {
            return coded->at(cell);
        }
        return dense.empty() ? uniform : dense[cell];
    }
    [[nodiscard]] auto cells(
        std::array<Value, voxel_page_volume>& scratch
    ) const -> std::span<const Value, voxel_page_volume> {
        if (coded != nullptr) {
            coded->expand(scratch);
            return scratch;
        }
        if (dense.empty()) {
            scratch.fill(uniform);
            return scratch;
        }
        return std::span<const Value, voxel_page_volume>{dense.data(), voxel_page_volume};
    }
};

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

    struct coded_payload {
        page_dictionary<Value> cells;
        uint32 owners = 0;
    };

    template <typename Payload>
    struct payload_pool {
        static constexpr uint32 block_pages = 8;
        uint32 next                         = 0;
        std::vector<std::unique_ptr<std::array<Payload, block_pages>>> blocks;
        std::vector<Payload*> free;

        auto take() -> Payload* {
            Payload* held = nullptr;
            if (!free.empty()) {
                held = free.back();
                free.pop_back();
            } else {
                const uint32 block = next / block_pages;
                if (block == blocks.size()) {
                    blocks.push_back(std::make_unique<std::array<Payload, block_pages>>());
                }
                held = &(*blocks[block])[next % block_pages];
                ++next;
            }
            held->owners = 1;
            return held;
        }

        auto release(
            Payload* held
        ) -> void {
            if (--held->owners == 0) {
                free.push_back(held);
            }
        }

        [[nodiscard]] auto memory_bytes() const -> uint64 {
            return static_cast<uint64>(blocks.size()) * sizeof(std::array<Payload, block_pages>) +
                static_cast<uint64>(blocks.capacity()) * sizeof(blocks.front()) +
                static_cast<uint64>(free.capacity()) * sizeof(Payload*);
        }
    };

    struct arena {
        uint32 owners = 1;
        payload_pool<payload> dense;
        payload_pool<coded_payload> coded;

        [[nodiscard]] auto memory_bytes() const -> uint64 {
            return sizeof(arena) + dense.memory_bytes() + coded.memory_bytes();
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
        , free_(other.free_)
        , coded_(other.coded_.size(), nullptr)
        , coded_free_(other.coded_free_) {
        for (std::size_t i = 0; i < dense_.size(); ++i) {
            if (other.dense_[i] != nullptr) {
                dense_[i]        = backing_().dense.take();
                dense_[i]->cells = other.dense_[i]->cells;
            }
        }
        for (std::size_t i = 0; i < coded_.size(); ++i) {
            if (other.coded_[i] != nullptr) {
                coded_[i]        = backing_().coded.take();
                coded_[i]->cells = other.coded_[i]->cells;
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
        , coded_(std::move(other.coded_))
        , coded_free_(std::move(other.coded_free_))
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
            coded_        = std::move(other.coded_);
            coded_free_   = std::move(other.coded_free_);
            writable_     = std::move(other.writable_);
            arena_        = std::exchange(other.arena_, nullptr);
            copied_pages_ = other.copied_pages_;
        }
        return *this;
    }

    [[nodiscard]] auto fork_shared() const -> voxel_layer {
        voxel_layer result{page_count_, logical_size_};
        result.entries_    = entries_;
        result.dense_      = dense_;
        result.free_       = free_;
        result.coded_      = coded_;
        result.coded_free_ = coded_free_;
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
            for (auto* held : coded_) {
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
        if ((entry & dense_flag) != 0) {
            return dense_[entry & ~dense_flag]->cells[static_cast<std::size_t>(cell)];
        }
        if ((entry & coded_flag) != 0) {
            return coded_[entry & ~coded_flag]->cells.at(static_cast<std::size_t>(cell));
        }
        return unpacked_(entry);
    }

    [[nodiscard]] auto whole_page(
        std::size_t page
    ) const -> std::optional<Value> {
        if (entries_.empty()) {
            return Value{};
        }
        const uint32 entry = entries_[page];
        if ((entry & (dense_flag | coded_flag)) != 0) {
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
        const uint32 entry = entries_[page];
        if ((entry & coded_flag) != 0) {
            return {{}, {}, &coded_[entry & ~coded_flag]->cells};
        }
        return {{}, cells_of(page)};
    }

    [[nodiscard]] auto is_coded(
        std::size_t page
    ) const -> bool {
        return !entries_.empty() && (entries_[page] & coded_flag) != 0;
    }

    auto adopt_coded(
        std::size_t page, const page_dictionary<Value>& cells
    ) -> void {
        if (entries_.empty()) {
            entries_.assign(page_count_, 0);
        }
        uint32& entry = entries_[page];
        release_entry_(entry);
        entry = coded_flag | take_coded_slot_(cells);
        if (!writable_.empty()) {
            writable_[page] = 1;
        }
    }

    auto code_pages(
        bool only_written
    ) -> uint32 {
        uint32 coded = 0;
        page_dictionary<Value> scratch;
        for (std::size_t page = 0; page < entries_.size(); ++page) {
            uint32& entry = entries_[page];
            if ((entry & dense_flag) == 0) {
                continue;
            }
            if (only_written && !writable_.empty() && writable_[page] == 0) {
                continue;
            }
            const uint32 slot = entry & ~dense_flag;
            if (!page_dictionary<Value>::encode(dense_[slot]->cells, scratch)) {
                continue;
            }
            drop_slot_(slot);
            entry = coded_flag | take_coded_slot_(scratch);
            ++coded;
        }
        return coded;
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
        if ((entry & coded_flag) != 0) {
            const uint32 coded_slot = entry & ~coded_flag;
            if (coded_[coded_slot]->cells.at(static_cast<std::size_t>(cell)) == value) {
                return;
            }
            const uint32 slot = take_slot_();
            coded_[coded_slot]->cells.expand(dense_[slot]->cells);
            drop_coded_slot_(coded_slot);
            entry = dense_flag | slot;
            if (!writable_.empty()) {
                copied_pages_ += writable_[page] == 0 ? 1U : 0U;
                writable_[page] = 1;
            }
        } else if ((entry & dense_flag) == 0) {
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
            auto* copy  = backing_().dense.take();
            copy->cells = dense_[slot]->cells;
            arena_->dense.release(dense_[slot]);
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
        release_entry_(entry);
        entry = packed_(value);
    }

    auto fill(
        Value value
    ) -> void {
        release_backing_();
        entries_.clear();
        dense_.clear();
        free_.clear();
        coded_.clear();
        coded_free_.clear();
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
            if ((entry & coded_flag) != 0) {
                const uint32 slot = entry & ~coded_flag;
                if (coded_[slot]->cells.count == 1) {
                    entry = packed_(coded_[slot]->cells.values[0]);
                    drop_coded_slot_(slot);
                }
            } else if ((entry & dense_flag) != 0) {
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
            static_cast<uint64>(coded_.capacity()) * sizeof(coded_payload*) +
            static_cast<uint64>(coded_free_.capacity()) * sizeof(uint32) +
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
        return (static_cast<uint64>(dense_.size() - free_.size()) * sizeof(page_cells)) +
            (static_cast<uint64>(coded_.size() - coded_free_.size()) *
             sizeof(page_dictionary<Value>));
    }
    [[nodiscard]] auto coded_page_count() const -> uint32 {
        return static_cast<uint32>(coded_.size() - coded_free_.size());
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
    static constexpr uint32 coded_flag = 1U << 30U;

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
        arena_->dense.release(dense_[slot]);
        dense_[slot] = nullptr;
        free_.push_back(slot);
    }

    auto drop_coded_slot_(
        uint32 slot
    ) -> void {
        arena_->coded.release(coded_[slot]);
        coded_[slot] = nullptr;
        coded_free_.push_back(slot);
    }

    auto release_entry_(
        uint32 entry
    ) -> void {
        if ((entry & dense_flag) != 0) {
            drop_slot_(entry & ~dense_flag);
        } else if ((entry & coded_flag) != 0) {
            drop_coded_slot_(entry & ~coded_flag);
        }
    }

    [[nodiscard]] auto take_coded_slot_(
        const page_dictionary<Value>& cells
    ) -> uint32 {
        auto* held  = backing_().coded.take();
        held->cells = cells;
        if (!coded_free_.empty()) {
            const uint32 slot = coded_free_.back();
            coded_free_.pop_back();
            coded_[slot] = held;
            return slot;
        }
        coded_.push_back(held);
        return static_cast<uint32>(coded_.size() - 1);
    }

    auto release_backing_() -> void {
        if (arena_ == nullptr) {
            return;
        }
        for (auto* held : dense_) {
            if (held != nullptr) {
                arena_->dense.release(held);
            }
        }
        for (auto* held : coded_) {
            if (held != nullptr) {
                arena_->coded.release(held);
            }
        }
        if (--arena_->owners == 0) {
            delete arena_;
        }
        arena_ = nullptr;
    }

    [[nodiscard]] auto take_slot_() -> uint32 {
        auto* held = backing_().dense.take();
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
    std::vector<coded_payload*> coded_;
    std::vector<uint32> coded_free_;
    mutable std::vector<uint8> writable_;
    arena* arena_        = nullptr;
    uint64 copied_pages_ = 0;
};

using material_layer = voxel_layer<material_id>;

using state_layer = voxel_layer<voxel_state>;

}  // namespace vw::content
