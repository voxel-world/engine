export module vw.world;

import std;

export import :ecs;
export import :physics;
export import :scene;
export import :spatial;
export import :spatial.collision_catalog;
export import :components;
export import :generation;
export import :light;
export import :storage;
export import :residency.shells;
export import :residency.column_streamer;
export import :grid;
export import :flora.grass;
export import :systems;
export import :tick_events;

import vw.core;
export import vw.world.content;

// см. docs/README.md
export namespace vw::ecs {

template <typename C>
struct edit final {};

template <typename C>
concept system_output = requires { typename C::written_by; };

struct edit_hook final {
    void* owner                   = nullptr;
    void (*invoke)(void*, entity) = nullptr;
};

enum class world_dormancy_error : uint8 {
    busy,
    invalid_entity,
    wrong_state,
    not_root,
    malformed_group,
    external_reference,
    unsupported_component,
    unsupported_system,
    component_conflict,
};

}  // namespace vw::ecs

namespace vw::ecs::detail {

template <typename C>
struct access final {
    using stored                = C;
    static constexpr bool edits = false;

    static auto pass(
        C& part
    ) -> const C& {
        return part;
    }
};

template <typename C>
struct access<edit<C>> final {
    static_assert(!system_output<C>, "an output component is written only by its system");

    using stored                = C;
    static constexpr bool edits = true;

    static auto pass(
        C& part
    ) -> C& {
        return part;
    }
};

}  // namespace vw::ecs::detail

export namespace vw::ecs {

class world final {
public:
    [[nodiscard]] auto deactivate(entity root) -> std::expected<void, world_dormancy_error>;
    [[nodiscard]] auto reactivate(entity root) -> std::expected<void, world_dormancy_error>;

    class modifier {
    public:
        modifier(
            world& w, entity ent
        )
            : world_{&w}, ent_{ent} {}

        template <typename C>
        auto with(
            C&& value = {}
        ) -> modifier& {
            world_->add_component_<C>(ent_, std::forward<C>(value));
            return *this;
        }

        template <typename C>
        auto without() -> modifier& {
            world_->remove_component_<C>(ent_);
            return *this;
        }

        [[nodiscard]] auto get_entity() const -> entity {
            return ent_;
        }

    private:
        world* world_;
        entity ent_;
    };

    class batch_modifier {
    public:
        batch_modifier(
            world& w, std::vector<entity> entities
        )
            : world_{&w}, entities_{std::move(entities)} {}

        template <typename C>
        auto with(
            const C& value = {}
        ) -> batch_modifier& {
            world_->batch_add_component_<C>(entities_, value);
            return *this;
        }

        template <typename C>
        auto without() -> batch_modifier& {
            world_->batch_remove_component_<C>(entities_);
            return *this;
        }

        [[nodiscard]] auto get_entities() const -> const std::vector<entity>& {
            return entities_;
        }

        [[nodiscard]] auto release_entities() -> std::vector<entity> {
            return std::move(entities_);
        }

    private:
        world* world_;
        std::vector<entity> entities_;
    };

    explicit world(const voxel_catalog& catalog = default_voxel_catalog());
    world(const voxel_catalog& catalog, collision_catalog collisions);
    world(const voxel_catalog&&)                    = delete;
    world(const voxel_catalog&&, collision_catalog) = delete;
    ~world();

    world(const world&)                    = delete;
    auto operator=(const world&) -> world& = delete;
    world(world&&)                         = delete;
    auto operator=(world&&) -> world&      = delete;

    static constexpr float32 tick_seconds = physics::step_clock::step_seconds;

    [[nodiscard]] auto collisions() const -> const collision_catalog& {
        return collisions_;
    }

    auto update(float32 frame_seconds) -> void;
    auto step() -> void;

    [[nodiscard]] auto tick_count() const -> uint64 {
        return clock_.get_tick();
    }

    [[nodiscard]] auto into_tick() const -> float32 {
        return clock_.into_step();
    }

    [[nodiscard]] auto elapsed_seconds() const -> float64 {
        return elapsed_seconds_;
    }

    [[nodiscard]] auto tick_lag_seconds() const -> float32 {
        return clock_.get_owed_seconds();
    }

    [[nodiscard]] auto is_ticking() const -> bool {
        return ticking_;
    }

    [[nodiscard]] auto catalog() const -> const voxel_catalog& {
        return *catalog_;
    }

    [[nodiscard]] auto create() -> modifier;
    [[nodiscard]] auto modify(entity ent) -> modifier;
    auto destroy(entity ent) noexcept -> void;

    [[nodiscard]] auto batch_create(uint32 count) -> batch_modifier;
    [[nodiscard]] auto batch_modify(std::vector<entity> entities) -> batch_modifier;
    auto batch_destroy(const std::vector<entity>& entities) noexcept -> void;

    template <typename T>
    [[nodiscard]] auto has(
        entity ent
    ) const -> bool {
        return registry_.has<T>(ent);
    }

    template <typename T>
    [[nodiscard]] auto try_get(
        entity ent
    ) const -> const T* {
        return registry_.try_get<T>(ent);
    }

    template <typename T>
    [[nodiscard]] auto get(
        entity ent
    ) const -> const T& {
        return registry_.get<T>(ent);
    }

    // см. docs/README.md
    template <typename T>
        requires(!system_output<T>)
    [[nodiscard]] auto try_edit(
        entity ent
    ) -> T* {
        T* part = registry_.try_get<T>(ent);
        if (part != nullptr) {
            note_edit_(component_id_of<T>(), ent);
        }
        return part;
    }

    // см. docs/README.md
    template <typename T>
    auto watch_edits(
        edit_hook hook
    ) -> void {
        const uint32 id = component_id_of<T>();
        registry_.watch(id);
        if (id >= edit_hooks_.size()) {
            edit_hooks_.resize(static_cast<std::size_t>(id) + 1);
        }
        edit_hooks_[id] = hook;
    }

    template <typename T>
        requires(!system_output<T>)
    [[nodiscard]] auto edit(
        entity ent
    ) -> T& {
        return *try_edit<T>(ent);
    }

    template <typename... Cs, typename Fn>
    auto for_each(
        Fn&& fn
    ) -> void {
        const std::array<bool, sizeof...(Cs)> marks{
            (detail::access<Cs>::edits &&
             registry_.is_watched(component_id_of<typename detail::access<Cs>::stored>()))...
        };
        const bool marking = std::ranges::contains(marks, true);
        registry_.for_each<typename detail::access<Cs>::stored...>(
            [&](entity ent, typename detail::access<Cs>::stored&... parts) {
                if (marking) {
                    mark_edits_<Cs...>(ent, marks);
                }
                fn(ent, detail::access<Cs>::pass(parts)...);
            }
        );
    }

    template <typename S, typename... Args>
        requires world_system<S> && std::constructible_from<S, world&, Args...>
    auto add_system(
        tick_stage stage, Args&&... args
    ) -> S& {
        return add_system_<S>(stage, std::nullopt, std::forward<Args>(args)...);
    }

    template <typename S, typename Before, typename... Args>
        requires world_system<S> && world_system<Before> &&
        std::constructible_from<S, world&, Args...>
    auto add_system_before(
        tick_stage stage, Args&&... args
    ) -> S& {
        return add_system_<S>(stage, system_id_of<Before>(), std::forward<Args>(args)...);
    }

    template <typename S>
    [[nodiscard]] auto system() -> S& {
        return *static_cast<S*>(scheduler_.instance(system_id_of<S>()));
    }

    template <typename S>
    [[nodiscard]] auto system() const -> const S& {
        return *static_cast<const S*>(scheduler_.instance(system_id_of<S>()));
    }

    template <typename S>
    [[nodiscard]] auto try_system() -> S* {
        return static_cast<S*>(scheduler_.instance(system_id_of<S>()));
    }

    template <typename S>
    [[nodiscard]] auto try_system() const -> const S* {
        return static_cast<const S*>(scheduler_.instance(system_id_of<S>()));
    }

    template <typename R, typename... Args>
        requires std::constructible_from<R, Args...>
    auto add_resource(
        Args&&... args
    ) -> R& {
        return resources_.add<R>(std::forward<Args>(args)...);
    }

    template <typename R>
    [[nodiscard]] auto resource() -> R& {
        return *resources_.find<R>();
    }

    template <typename R>
    [[nodiscard]] auto resource() const -> const R& {
        return *resources_.find<R>();
    }

    template <typename R>
    [[nodiscard]] auto try_resource() -> R* {
        return resources_.find<R>();
    }

    template <typename R>
    [[nodiscard]] auto try_resource() const -> const R* {
        return resources_.find<R>();
    }

    [[nodiscard]] auto registry() -> ecs::registry&;

    template <typename T>
    [[nodiscard]] auto changed() const -> const std::vector<entity>& {
        return registry_.changed<T>();
    }

    [[nodiscard]] auto destroyed() const -> const std::vector<entity>&;

    template <typename T>
    auto post_tick_event(
        T body
    ) -> void {
        tick_events_.post<T>(ticking_ ? tick_count() : tick_count() + 1, std::move(body));
    }

    template <typename T>
    [[nodiscard]] auto tick_events(
        tick_event_cursor& cursor
    ) const -> std::span<const T> {
        return tick_events_.read<T>(cursor);
    }

    [[nodiscard]] auto get_system_timings() const -> std::span<const system_timing>;

private:
    friend struct world_edit_storage;

    template <typename S, typename... Args>
        requires world_system<S> && std::constructible_from<S, world&, Args...>
    auto add_system_(
        tick_stage stage, std::optional<uint32> before, Args&&... args
    ) -> S& {
        if (!dormant_units_.empty()) {
            throw std::logic_error("a system cannot be installed while world units are dormant");
        }
        if (before) {
            scheduler_.validate_before(*before, stage);
        }
        auto owned = std::make_unique<S>(*this, std::forward<Args>(args)...);
        S& added   = *owned;

        scheduler_.add(
            system_id_of<S>(),
            stage,
            detail::system_slot{
                .instance = owned.get(),
                .update   = +[](void* self, float32 dt) { static_cast<S*>(self)->update(dt); },
                .show     = show_thunk_<S>(),
                .shutdown = shutdown_thunk_<S>(),
                .destroy  = +[](void* self) { delete static_cast<S*>(self); },
                .name     = S::system_name,
            },
            before
        );
        static_cast<void>(owned.release());

        if constexpr (has_observed_components<S>) {
            observe_(added, typename S::observed_components{});
        }
        ++installed_systems_;
        if constexpr (requires { S::supports_dormancy; }) {
            if constexpr (S::supports_dormancy) {
                ++dormancy_supported_systems_;
            }
        }
        return added;
    }

    template <typename C>
    auto stage_component_(
        entity ent, C&& value
    ) -> void {
        using T = std::remove_cvref_t<C>;
        remember_remove_hook_<T>();
        registry_.add<T>(ent, std::forward<C>(value));
    }

    template <typename C>
    auto notify_component_added_(
        entity ent
    ) -> void {
        invoke_hooks_(on_add_hooks_, component_id_of<C>(), ent);
    }

    template <typename S>
    [[nodiscard]] static auto show_thunk_() -> void (*)(void*, float32) {
        if constexpr (shows_each_frame<S>) {
            return +[](void* self, float32 seconds) { static_cast<S*>(self)->show(seconds); };
        } else {
            return nullptr;
        }
    }

    template <typename S>
    [[nodiscard]] static auto shutdown_thunk_() -> void (*)(void*) {
        if constexpr (has_shutdown<S>) {
            return +[](void* self) { static_cast<S*>(self)->shutdown(); };
        } else {
            return nullptr;
        }
    }

    template <typename S, typename... Cs>
    auto observe_(
        S& observer, component_list<Cs...>
    ) -> void {
        (observe_component_<S, Cs>(observer), ...);
    }

    template <typename S, typename C>
    auto observe_component_(
        S& observer
    ) -> void {
        static_assert(
            has_on_add<S, C> || has_on_remove<S, C>,
            "an observed component needs on_add<C> or on_remove<C> in the system"
        );

        if constexpr (has_on_add<S, C>) {
            add_hook_(
                on_add_hooks_,
                component_id_of<C>(),
                detail::component_hook{
                    .system = std::addressof(observer),
                    .invoke = +[](void* self, entity ent) {
                        static_cast<S*>(self)->template on_add<C>(ent);
                    },
                }
            );
        }
        if constexpr (has_on_remove<S, C>) {
            add_hook_(
                on_remove_hooks_,
                component_id_of<C>(),
                detail::component_hook{
                    .system = std::addressof(observer),
                    .invoke = +[](void* self, entity ent) {
                        static_cast<S*>(self)->template on_remove<C>(ent);
                    },
                }
            );
        }
    }

    static auto invoke_hooks_(
        const detail::component_hook_table& hooks, uint32 component_id, entity ent
    ) -> void {
        if (component_id >= hooks.size()) {
            return;
        }
        for (const auto& hook : hooks[component_id]) {
            hook.invoke(hook.system, ent);
        }
    }

    auto add_engine_systems_() -> void;
    auto add_hook_(
        detail::component_hook_table& hooks, uint32 component_id, detail::component_hook hook
    ) -> void;
    auto tick_() -> void;
    auto show_(float32 frame_seconds) -> void;
    auto report_late_changes_() -> void;

    template <typename T>
    auto add_component_(
        entity ent, T&& value = {}
    ) -> void {
        using C = std::remove_cvref_t<T>;
        remember_remove_hook_<C>();
        registry_.add<C>(ent, std::forward<T>(value));
        invoke_hooks_(on_add_hooks_, component_id_of<C>(), ent);
    }

    template <typename T>
    auto remove_component_(
        entity ent
    ) noexcept -> void {
        if (registry_.dormant(ent)) {
            return;
        }
        invoke_hooks_(on_remove_hooks_, component_id_of<T>(), ent);
        registry_.remove<T>(ent);
    }

    template <typename T>
    auto batch_add_component_(
        const std::vector<entity>& entities, const T& value = {}
    ) -> void {
        remember_remove_hook_<T>();
        registry_.batch_add<T>(entities, value);
        for (auto ent : entities) {
            invoke_hooks_(on_add_hooks_, component_id_of<T>(), ent);
        }
    }

    template <typename T>
    auto batch_remove_component_(
        const std::vector<entity>& entities
    ) noexcept -> void {
        for (auto ent : entities) {
            if (!registry_.dormant(ent)) {
                invoke_hooks_(on_remove_hooks_, component_id_of<T>(), ent);
            }
        }
        registry_.batch_remove<T>(entities);
    }

    template <typename T>
    auto remember_remove_hook_() -> void {
        const uint32 id = component_id_of<T>();
        if (id >= remove_hooks_.size()) {
            remove_hooks_.resize(id + 1, nullptr);
        }
        if (remove_hooks_[id] == nullptr) {
            remove_hooks_[id] = +[](world& w, entity ent) { w.remove_component_<T>(ent); };
        }
    }

    auto detach_components_(entity ent) noexcept -> void;
    struct dormant_unit final {
        entity root;
        std::vector<entity> members;
        physics_dormancy_state physics;
    };
    struct dormant_member final {
        entity member = invalid_entity;
        entity root   = invalid_entity;
        uint32 slot   = 0;
    };
    struct dormancy_visit final {
        entity member = invalid_entity;
        uint32 stamp  = 0;
    };
    [[nodiscard]] auto collect_dormancy_group_(entity root) const
        -> std::expected<std::vector<entity>, world_dormancy_error>;
    [[nodiscard]] auto check_dormancy_links_(std::span<const entity> members) const
        -> std::expected<void, world_dormancy_error>;
    [[nodiscard]] auto dormant_unit_slot_(entity root) const -> std::size_t;
    auto erase_dormant_unit_(std::size_t slot) -> void;
    auto destroy_dormant_unit_(std::size_t slot) noexcept -> void;

    template <typename... Cs>
    auto mark_edits_(
        entity ent, const std::array<bool, sizeof...(Cs)>& marks
    ) -> void {
        std::size_t at = 0;
        ((marks[at++] ? note_edit_(component_id_of<typename detail::access<Cs>::stored>(), ent) :
                        void()),
         ...);
    }

    auto note_edit_(
        uint32 component_id, entity ent
    ) -> void {
        if (component_id < edit_hooks_.size() && edit_hooks_[component_id].invoke != nullptr) {
            edit_hooks_[component_id].invoke(edit_hooks_[component_id].owner, ent);
        } else if (registry_.is_watched(component_id)) {
            registry_.request_change(component_id, ent);
        }
    }

    physics::step_clock clock_;
    float64 elapsed_seconds_           = 0.0;
    bool ticking_                      = false;
    bool updating_                     = false;
    bool lifecycle_committing_         = false;
    uint32 installed_systems_          = 0;
    uint32 dormancy_supported_systems_ = 0;
    std::vector<dormant_unit> dormant_units_;
    std::vector<dormant_member> dormant_members_;
    mutable std::vector<dormancy_visit> dormancy_visits_;
    mutable uint32 dormancy_visit_stamp_ = 0;

    const voxel_catalog* catalog_;
    const collision_catalog collisions_;

    ecs::registry registry_;
    resource_store resources_;
    system_scheduler scheduler_;
    std::vector<void (*)(world&, entity)> remove_hooks_;

    std::vector<edit_hook> edit_hooks_;
    detail::component_hook_table on_add_hooks_;
    detail::component_hook_table on_remove_hooks_;
    std::size_t reported_late_changes_ = 0;
    tick_event_bus tick_events_;
};
[[nodiscard]] inline auto body_box_of(
    const world& w, entity ent
) -> const collider_box* {
    const auto* collider = w.try_get<collider_component>(ent);
    return collider != nullptr ? collider->body() : nullptr;
}

}  // namespace vw::ecs
