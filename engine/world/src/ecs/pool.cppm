export module vw.world:ecs.pool;

import std;

import vw.core;
import vw.world.content;
import :ecs.entity;

export namespace vw::ecs {

class pool_base {
public:
    pool_base()                                    = default;
    virtual ~pool_base()                           = default;
    pool_base(const pool_base&)                    = delete;
    auto operator=(const pool_base&) -> pool_base& = delete;
    pool_base(pool_base&&)                         = delete;
    auto operator=(pool_base&&) -> pool_base&      = delete;

    virtual auto remove(entity e) -> void                                            = 0;
    virtual auto clear() -> void                                                     = 0;
    virtual auto reserve(uint32 count) -> void                                       = 0;
    [[nodiscard]] virtual auto make_empty() const -> std::unique_ptr<pool_base>      = 0;
    [[nodiscard]] virtual auto storage_key() const -> const void*                    = 0;
    [[nodiscard]] virtual auto compatible_with(const pool_base& other) const -> bool = 0;
    [[nodiscard]] virtual auto transfer_supported() const -> bool                    = 0;
    virtual auto prepare_insert(uint32 count, uint32 largest_index) -> void          = 0;
    virtual auto move_to(entity e, pool_base& destination) -> void                   = 0;

    [[nodiscard]] virtual auto memory_bytes() const -> std::size_t {
        return (dense_entities_.capacity() * sizeof(entity)) +
            (sparse_indices_.capacity() * sizeof(uint32));
    }

    auto batch_remove(
        const std::vector<entity>& entities
    ) -> void {
        for (auto e : entities) {
            remove(e);
        }
    }

    [[nodiscard]] auto has(
        entity e
    ) const -> bool {
        return find_slot(e) != entity::invalid_index;
    }

    [[nodiscard]] auto find_slot(
        entity e
    ) const -> uint32 {
        if (e.index >= sparse_indices_.size()) {
            return entity::invalid_index;
        }
        const uint32 slot = sparse_indices_[e.index];
        return slot != entity::invalid_index && dense_entities_[slot] == e ?
            slot :
            entity::invalid_index;
    }

    [[nodiscard]] auto slot_of(
        entity e
    ) const -> uint32 {
        return sparse_indices_[e.index];
    }

    [[nodiscard]] auto size() const -> uint32 {
        return static_cast<uint32>(dense_entities_.size());
    }

    [[nodiscard]] auto entities() const -> const std::vector<entity>& {
        return dense_entities_;
    }

    [[nodiscard]] auto sparse() const -> std::span<const uint32> {
        return sparse_indices_;
    }

protected:
    struct slot {
        uint32 index = entity::invalid_index;
        bool fresh   = false;
    };

    auto reserve_slot_(entity e) -> slot;

    struct removal {
        uint32 index = entity::invalid_index;
        uint32 last  = entity::invalid_index;
    };

    auto release_slot_(entity e) -> removal;

    auto clear_slots_() -> void;

    auto reserve_dense_(
        uint32 count
    ) -> void {
        dense_entities_.reserve(count);
    }

    auto prepare_slots_(uint32 count, uint32 largest_index) -> uint32;

private:
    std::vector<entity> dense_entities_;
    std::vector<uint32> sparse_indices_;
};

template <typename T>
class component_pool final : public pool_base {
public:
    [[nodiscard]] auto make_empty() const -> std::unique_ptr<pool_base> override {
        return std::make_unique<component_pool<T>>();
    }

    [[nodiscard]] auto storage_key() const -> const void* override {
        return &storage_key_;
    }

    [[nodiscard]] auto compatible_with(
        const pool_base& other
    ) const -> bool override {
        return storage_key() == other.storage_key();
    }

    [[nodiscard]] auto transfer_supported() const -> bool override {
        return std::is_nothrow_move_constructible_v<T> && std::is_nothrow_destructible_v<T>;
    }

    auto prepare_insert(
        uint32 count, uint32 largest_index
    ) -> void override {
        dense_.reserve(prepare_slots_(count, largest_index));
    }

    auto move_to(
        entity e, pool_base& destination
    ) -> void override {
        if constexpr (std::is_nothrow_move_constructible_v<T> &&
                      std::is_nothrow_destructible_v<T>) {
            auto& target = static_cast<component_pool<T>&>(destination);
            target.emplace(e, std::move(get_unchecked(e)));
            remove(e);
        } else {
            std::terminate();
        }
    }

    template <typename... Args>
    auto emplace(
        entity e, Args&&... args
    ) -> T& {
        const auto [index, fresh] = reserve_slot_(e);

        if (fresh) {
            dense_.emplace_back(std::forward<Args>(args)...);
        } else {
            std::destroy_at(std::addressof(dense_[index]));
            std::construct_at(std::addressof(dense_[index]), std::forward<Args>(args)...);
        }

        return dense_[index];
    }

    auto remove(
        entity e
    ) -> void override {
        const auto [index, last] = release_slot_(e);
        if (index == entity::invalid_index) [[unlikely]] {
            return;
        }

        if (index != last) {
            std::destroy_at(std::addressof(dense_[index]));
            std::construct_at(std::addressof(dense_[index]), std::move(dense_[last]));
        }

        dense_.pop_back();
    }

    auto clear() -> void override {
        clear_slots_();
        dense_.clear();
    }

    auto reserve(
        uint32 count
    ) -> void override {
        reserve_dense_(count);
        dense_.reserve(count);
    }

    [[nodiscard]] auto memory_bytes() const -> std::size_t override {
        return pool_base::memory_bytes() + (dense_.capacity() * sizeof(T));
    }

    [[nodiscard]] auto get(
        entity e
    ) -> T* {
        const uint32 slot = find_slot(e);
        return slot != entity::invalid_index ? std::addressof(dense_[slot]) : nullptr;
    }

    [[nodiscard]] auto get(
        entity e
    ) const -> const T* {
        const uint32 slot = find_slot(e);
        return slot != entity::invalid_index ? std::addressof(dense_[slot]) : nullptr;
    }

    [[nodiscard]] auto get_unchecked(
        entity e
    ) -> T& {
        return dense_[slot_of(e)];
    }

    [[nodiscard]] auto at(
        uint32 index
    ) -> T& {
        return dense_[index];
    }

    [[nodiscard]] auto at(
        uint32 index
    ) const -> const T& {
        return dense_[index];
    }

    [[nodiscard]] auto data() -> T* {
        return dense_.data();
    }

    [[nodiscard]] auto data() const -> const T* {
        return dense_.data();
    }

private:
    inline static uint8 storage_key_ = 0;
    std::vector<T> dense_;
};

struct component_layout {
    uint32 size  = 0;
    uint32 align = alignof(std::max_align_t);
};

class dynamic_pool final : public pool_base {
public:
    explicit dynamic_pool(
        component_layout layout
    )
        : layout_{layout} {}

    [[nodiscard]] auto make_empty() const -> std::unique_ptr<pool_base> override {
        return std::make_unique<dynamic_pool>(layout_);
    }

    [[nodiscard]] auto storage_key() const -> const void* override {
        return &storage_key_;
    }

    [[nodiscard]] auto compatible_with(
        const pool_base& other
    ) const -> bool override {
        if (storage_key() != other.storage_key()) {
            return false;
        }
        const auto& target = static_cast<const dynamic_pool&>(other);
        return layout_.size == target.layout_.size && layout_.align == target.layout_.align;
    }

    [[nodiscard]] auto transfer_supported() const -> bool override {
        return true;
    }

    auto prepare_insert(
        uint32 count, uint32 largest_index
    ) -> void override {
        const uint32 capacity = prepare_slots_(count, largest_index);
        data_.reserve(static_cast<std::size_t>(capacity) * layout_.size);
    }

    auto move_to(
        entity e, pool_base& destination
    ) -> void override {
        auto& target = static_cast<dynamic_pool&>(destination);
        std::memcpy(target.emplace(e), get(e), layout_.size);
        remove(e);
    }

    auto emplace(
        entity e
    ) -> void* {
        const auto [index, fresh] = reserve_slot_(e);
        if (fresh) {
            data_.resize(data_.size() + layout_.size);
        }
        return at(index);
    }

    auto remove(
        entity e
    ) -> void override {
        const auto [index, last] = release_slot_(e);
        if (index == entity::invalid_index) [[unlikely]] {
            return;
        }

        if (index != last) {
            std::memcpy(at(index), at(last), layout_.size);
        }

        data_.resize(data_.size() - layout_.size);
    }

    auto clear() -> void override {
        clear_slots_();
        data_.clear();
    }

    auto reserve(
        uint32 count
    ) -> void override {
        reserve_dense_(count);
        data_.reserve(static_cast<std::size_t>(count) * layout_.size);
    }

    [[nodiscard]] auto memory_bytes() const -> std::size_t override {
        return pool_base::memory_bytes() + data_.capacity();
    }

    [[nodiscard]] auto get(
        entity e
    ) -> void* {
        return has(e) ? at(slot_of(e)) : nullptr;
    }

    [[nodiscard]] auto get(
        entity e
    ) const -> const void* {
        return has(e) ? at(slot_of(e)) : nullptr;
    }

    [[nodiscard]] auto at(
        uint32 index
    ) -> void* {
        return data_.data() + (static_cast<std::size_t>(index) * layout_.size);
    }

    [[nodiscard]] auto at(
        uint32 index
    ) const -> const void* {
        return data_.data() + (static_cast<std::size_t>(index) * layout_.size);
    }

    [[nodiscard]] auto layout() const -> const component_layout& {
        return layout_;
    }

private:
    inline static uint8 storage_key_ = 0;
    component_layout layout_;
    std::vector<std::byte> data_;
};

}  // namespace vw::ecs
