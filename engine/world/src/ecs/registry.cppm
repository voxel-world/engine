export module vw.world:ecs.registry;

import std;

import vw.core;
import vw.world.content;
import :ecs.entity;
import :ecs.pool;

namespace vw::ecs::detail {
auto next_component_id() -> uint32;

class change_set final {
public:
    auto insert(
        entity e
    ) -> void {
        if (e.index >= slots_.size()) {
            slots_.resize(static_cast<std::size_t>(e.index) + 1, 0);
        }
        const uint32 slot = slots_[e.index];
        if (slot != 0 && entities_[slot - 1] == e) {
            return;
        }
        entities_.push_back(e);
        slots_[e.index] = static_cast<uint32>(entities_.size());
    }

    auto swap(
        change_set& other
    ) noexcept -> void {
        entities_.swap(other.entities_);
        slots_.swap(other.slots_);
    }

    auto clear() -> void {
        for (const entity e : entities_) {
            slots_[e.index] = 0;
        }
        entities_.clear();
    }

    auto erase(
        entity e
    ) -> void {
        if (e.index >= slots_.size()) {
            return;
        }
        const uint32 slot = slots_[e.index];
        if (slot == 0 || entities_[slot - 1] != e) {
            return;
        }
        const entity last   = entities_.back();
        entities_[slot - 1] = last;
        slots_[last.index]  = slot;
        entities_.pop_back();
        slots_[e.index] = 0;
    }

    auto prepare_insert(
        uint32 count, uint32 largest_index
    ) -> void {
        constexpr uint64 limit = std::numeric_limits<uint32>::max();
        const uint64 needed    = static_cast<uint64>(entities_.size()) + count;
        if (needed > limit) {
            throw std::length_error("component changes exceed the change-set index range");
        }
        const uint64 capacity = static_cast<uint64>(entities_.capacity());
        if (needed > capacity) {
            const uint64 grown = std::max(needed, std::min(limit, capacity + (capacity / 2) + 1));
            entities_.reserve(static_cast<std::size_t>(grown));
        }
        if (largest_index >= slots_.size()) {
            slots_.resize(static_cast<std::size_t>(largest_index) + 1, 0);
        }
    }

    [[nodiscard]] auto view() const -> const std::vector<entity>& {
        return entities_;
    }

private:
    std::vector<entity> entities_;
    std::vector<uint32> slots_;
};
}  // namespace vw::ecs::detail

export namespace vw::ecs {

template <typename T>
auto component_id_of() -> uint32 {
    static const uint32 id = detail::next_component_id();
    return id;
}

template <typename... Cs>
class component_view;

inline constexpr uint32 no_change_actor = std::numeric_limits<uint32>::max();

struct late_change {
    uint32 component_id = 0;
    uint32 reader       = no_change_actor;
    uint32 writer       = no_change_actor;

    [[nodiscard]] auto operator==(const late_change&) const -> bool = default;
};

enum class dormancy_error : uint8 {
    invalid_entity,
    wrong_state,
    duplicate_entity,
    unsupported_component,
    component_conflict,
};

class registry final {
public:
    [[nodiscard]] auto create() -> entity;
    [[nodiscard]] auto batch_create(uint32 count) -> std::vector<entity>;

    auto destroy(entity e) -> void;
    auto batch_destroy(const std::vector<entity>& entities) -> void;
    [[nodiscard]] auto deactivate(std::span<const entity> entities)
        -> std::expected<void, dormancy_error>;
    [[nodiscard]] auto reactivate(std::span<const entity> entities)
        -> std::expected<void, dormancy_error>;

    [[nodiscard]] auto alive(
        entity e
    ) const -> bool {
        return entity_pool_.has(e);
    }

    [[nodiscard]] auto exists(
        entity e
    ) const -> bool {
        return entity_pool_.exists(e);
    }

    [[nodiscard]] auto dormant(
        entity e
    ) const -> bool {
        return entity_pool_.dormant(e);
    }
    [[nodiscard]] auto alive_entities() const -> std::vector<entity>;
    [[nodiscard]] auto destroyed() const -> const std::vector<entity>&;

    auto ensure_pool(uint32 component_id, component_layout layout) -> dynamic_pool&;

    [[nodiscard]] auto try_pool(
        uint32 component_id
    ) -> pool_base* {
        return component_id < pools_.size() ? pools_[component_id].get() : nullptr;
    }

    [[nodiscard]] auto try_pool(
        uint32 component_id
    ) const -> const pool_base* {
        return component_id < pools_.size() ? pools_[component_id].get() : nullptr;
    }
    [[nodiscard]] auto pool_count() const -> uint32;

    auto remove_all(entity e) -> void;
    auto collect_components(entity e, std::vector<uint32>& ids_out) const -> void;

    auto add_change_dep(uint32 component_id, uint32 dependent_id) -> void;
    auto watch(uint32 component_id) -> void;

    [[nodiscard]] auto is_watched(
        uint32 component_id
    ) const -> bool {
        return component_id < watched_.size() && watched_[component_id] != 0;
    }

    auto notify_changed(uint32 component_id, entity e) -> void;
    auto request_change(uint32 component_id, entity e) -> void;
    [[nodiscard]] auto changed_set(uint32 component_id) const -> const std::vector<entity>&;
    [[nodiscard]] auto requested_set(uint32 component_id) const -> const std::vector<entity>&;
    auto clear_requested(uint32 component_id) -> void;
    auto clear_changed() -> void;
    auto begin_update() -> void;
    auto end_update() -> void;

    auto open_change_tick() -> void;
    auto set_change_actor(uint32 actor) -> void;
    [[nodiscard]] auto late_changes() const -> std::span<const late_change>;

    template <typename T>
    auto pool_of() -> component_pool<T>& {
        auto& slot = pool_slot_(component_id_of<T>());
        if (slot == nullptr) {
            slot = std::make_unique<component_pool<T>>();
        }
        return static_cast<component_pool<T>&>(*slot);
    }

    template <typename T>
    [[nodiscard]] auto try_pool_of() -> component_pool<T>* {
        return static_cast<component_pool<T>*>(try_pool(component_id_of<T>()));
    }

    template <typename T>
    [[nodiscard]] auto try_pool_of() const -> const component_pool<T>* {
        return static_cast<const component_pool<T>*>(try_pool(component_id_of<T>()));
    }

    template <typename T>
    auto reserve(
        uint32 count
    ) -> void {
        pool_of<T>().reserve(count);
    }

    [[nodiscard]] auto memory_bytes() const -> std::size_t;

    template <typename T, typename... Args>
    auto emplace(
        entity e, Args&&... args
    ) -> T& {
        if (dormant(e)) {
            std::terminate();
        }
        return pool_of<T>().emplace(e, std::forward<Args>(args)...);
    }

    template <typename T>
    auto add(
        entity e, T&& value = {}
    ) -> void {
        emplace<std::remove_cvref_t<T>>(e, std::forward<T>(value));
    }

    template <typename T>
    auto batch_add(
        const std::vector<entity>& entities, const T& value = {}
    ) -> void {
        for (const entity e : entities) {
            if (dormant(e)) {
                std::terminate();
            }
        }
        auto& pool = pool_of<T>();
        for (auto e : entities) {
            pool.emplace(e, value);
        }
    }

    // см. docs/README.md
    template <typename T>
    [[nodiscard]] auto has(
        entity e
    ) const -> bool {
        const auto* pool = try_pool_of<T>();
        return pool != nullptr && pool->has(e);
    }

    template <typename T>
    [[nodiscard]] auto try_get(
        entity e
    ) -> T* {
        auto* pool = try_pool_of<T>();
        return pool != nullptr ? pool->get(e) : nullptr;
    }

    template <typename T>
    [[nodiscard]] auto try_get(
        entity e
    ) const -> const T* {
        const auto* pool = try_pool_of<T>();
        return pool != nullptr ? pool->get(e) : nullptr;
    }

    template <typename T>
    [[nodiscard]] auto get(
        entity e
    ) -> T& {
        return *try_pool_of<T>()->get(e);
    }

    template <typename T>
    [[nodiscard]] auto get(
        entity e
    ) const -> const T& {
        return *try_pool_of<T>()->get(e);
    }

    template <typename T>
    auto remove(
        entity e
    ) -> void {
        if (dormant(e)) {
            return;
        }
        if (auto* pool = try_pool_of<T>()) {
            pool->remove(e);
        }
    }

    template <typename T>
    auto batch_remove(
        const std::vector<entity>& entities
    ) -> void {
        if (auto* pool = try_pool_of<T>()) {
            for (const entity e : entities) {
                if (!dormant(e)) {
                    pool->remove(e);
                }
            }
        }
    }

    template <typename... Cs>
    [[nodiscard]] auto view() -> component_view<Cs...> {
        return component_view<Cs...>(*this);
    }

    template <typename... Cs, typename Fn>
    auto for_each(
        Fn&& fn
    ) -> void {
        component_view<Cs...>(*this).for_each(std::forward<Fn>(fn));
    }

    template <typename T>
    auto watch() -> void {
        watch(component_id_of<T>());
    }

    template <typename T>
    auto request_change(
        entity e
    ) -> void {
        request_change(component_id_of<T>(), e);
    }

    template <typename T>
    [[nodiscard]] auto requested() const -> const std::vector<entity>& {
        return requested_set(component_id_of<T>());
    }

    template <typename T>
    auto clear_requested() -> void {
        clear_requested(component_id_of<T>());
    }

    template <typename T>
    auto notify_changed(
        entity e
    ) -> void {
        notify_changed(component_id_of<T>(), e);
    }

    template <typename T>
    [[nodiscard]] auto changed() const -> const std::vector<entity>& {
        return changed_set(component_id_of<T>());
    }

private:
    auto transition_(std::span<const entity> entities, bool restore)
        -> std::expected<void, dormancy_error>;
    auto destroy_components_(entity e) -> void;
    auto ensure_id_slot_(uint32 component_id) -> void;
    auto pool_slot_(uint32 component_id) -> std::unique_ptr<pool_base>&;

    auto mark_read_(uint32 component_id) const -> void;
    auto record_changed_(uint32 component_id, entity e) -> void;

    entity_pool entity_pool_;
    std::vector<std::unique_ptr<pool_base>> pools_;
    std::vector<std::unique_ptr<pool_base>> dormant_pools_;
    std::vector<std::vector<uint32>> change_deps_;
    std::vector<detail::change_set> request_sets_;
    std::vector<uint8> watched_;
    std::vector<detail::change_set> changed_sets_;
    std::vector<detail::change_set> pending_changed_sets_;
    mutable std::deque<std::atomic<uint64>> changed_reads_;
    std::vector<late_change> late_changes_;
    std::vector<entity> destroyed_set_;
    std::vector<entity> pending_destroyed_;
    bool updating_changes_ = false;
    uint64 change_tick_    = 1;
    uint32 change_actor_   = no_change_actor;
};

// см. docs/README.md
template <typename... Cs>
class component_view {
    template <typename C>
    struct cursor {
        C* dense                = nullptr;
        const uint32* sparse    = nullptr;
        std::size_t sparse_size = 0;

        [[nodiscard]] auto slot_of(
            entity e
        ) const -> uint32 {
            return e.index < sparse_size ? sparse[e.index] : entity::invalid_index;
        }
    };

public:
    explicit component_view(
        registry& reg
    )
        : registry_{&reg} {
        pick_entities_();
    }

    struct iterator {
        const component_view* view = nullptr;
        std::size_t index          = 0;
        std::array<uint32, sizeof...(Cs)> slots{};

        [[nodiscard]] auto operator==(
            const iterator& rhs
        ) const -> bool {
            return index == rhs.index;
        }

        [[nodiscard]] auto operator!=(
            const iterator& rhs
        ) const -> bool {
            return !(*this == rhs);
        }

        void operator++() {
            ++index;
            skip_missing();
        }

        [[nodiscard]] auto operator*() const -> std::tuple<entity, Cs&...> {
            return deref_(std::index_sequence_for<Cs...>{});
        }

        auto skip_missing() -> void {
            while (index < view->count_ &&
                   !locate_all_(view->owners_[index], std::index_sequence_for<Cs...>{})) {
                ++index;
            }
        }

    private:
        template <std::size_t... Is>
        [[nodiscard]] auto locate_all_(
            entity e, std::index_sequence<Is...>
        ) -> bool {
            ((slots[Is] = Is == view->driver_ ?
                  static_cast<uint32>(index) :
                  std::get<Is>(view->cursors_).slot_of(e)),
             ...);
            return ((slots[Is] != entity::invalid_index) && ...);
        }

        template <std::size_t... Is>
        [[nodiscard]] auto deref_(
            std::index_sequence<Is...>
        ) const -> std::tuple<entity, Cs&...> {
            return std::tuple<entity, Cs&...>{
                view->owners_[index], std::get<Is>(view->cursors_).dense[slots[Is]]...
            };
        }
    };

    [[nodiscard]] auto begin() const -> iterator {
        iterator it{this, 0};
        it.skip_missing();
        return it;
    }

    [[nodiscard]] auto end() const -> iterator {
        return iterator{this, count_};
    }

    template <typename Fn>
    auto for_each(
        Fn&& fn
    ) const -> void {
        for_each_(std::forward<Fn>(fn), std::index_sequence_for<Cs...>{});
    }

private:
    template <typename Fn, std::size_t... Is>
    auto for_each_(
        Fn&& fn, std::index_sequence<Is...>
    ) const -> void {
        if constexpr (sizeof...(Cs) == 1) {
            auto* dense = std::get<0>(cursors_).dense;
            for (std::size_t i = 0; i < count_; ++i) {
                fn(owners_[i], dense[i]);
            }
        } else {
            for (std::size_t i = 0; i < count_; ++i) {
                const entity e = owners_[i];
                const std::array<uint32, sizeof...(Cs)> slots{
                    (Is == driver_ ? static_cast<uint32>(i) : std::get<Is>(cursors_).slot_of(e))...
                };
                if (((slots[Is] != entity::invalid_index) && ...)) {
                    fn(e, std::get<Is>(cursors_).dense[slots[Is]]...);
                }
            }
        }
    }

    template <typename C>
    static auto make_cursor(
        component_pool<C>& pool
    ) -> cursor<C> {
        return {
            .dense       = pool.data(),
            .sparse      = pool.sparse().data(),
            .sparse_size = pool.sparse().size(),
        };
    }

    auto pick_entities_() -> void {
        if constexpr (sizeof...(Cs) == 0) {
            return;
        } else {
            const std::tuple<component_pool<Cs>*...> pools{
                registry_->template try_pool_of<Cs>()...
            };

            const bool complete =
                std::apply([](auto*... pool) -> bool { return ((pool != nullptr) && ...); }, pools);
            if (!complete) {
                return;
            }

            cursors_ = std::apply(
                [](auto*... pool) -> std::tuple<cursor<Cs>...> { return {make_cursor(*pool)...}; },
                pools
            );

            const auto sized = std::apply(
                [](auto*... pool)->std::array<const pool_base*, sizeof...(Cs)> {
                    return {pool...};
                },
                pools
            );

            const auto smallest =
                std::ranges::min_element(sized, [](const pool_base* a, const pool_base* b) -> bool {
                    return a->size() < b->size();
                });
            driver_ = static_cast<std::size_t>(smallest - sized.begin());
            owners_ = (*smallest)->entities().data();
            count_  = (*smallest)->size();
        }
    }

    registry* registry_ = nullptr;
    std::tuple<cursor<Cs>...> cursors_;
    const entity* owners_ = nullptr;
    std::size_t count_    = 0;
    std::size_t driver_   = 0;
};

}  // namespace vw::ecs
