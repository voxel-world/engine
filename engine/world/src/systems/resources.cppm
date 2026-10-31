export module vw.world:systems.resources;

import std;

import vw.core;

namespace vw::ecs::detail {

auto next_resource_id() -> uint32;

struct held_resource {
    void* value             = nullptr;
    void (*destroy)(void*) = nullptr;
};

}  // namespace vw::ecs::detail

// см. docs/architecture/world-systems.md#ресурсы
export namespace vw::ecs {

template <typename R>
auto resource_id_of() -> uint32 {
    static const uint32 id = detail::next_resource_id();
    return id;
}

class resource_store final {
public:
    resource_store() = default;
    ~resource_store();

    resource_store(const resource_store&)                    = delete;
    auto operator=(const resource_store&) -> resource_store& = delete;
    resource_store(resource_store&&)                         = delete;
    auto operator=(resource_store&&) -> resource_store&      = delete;

    template <typename R, typename... Args>
    auto add(
        Args&&... args
    ) -> R& {
        const uint32 id = resource_id_of<R>();
        if (find<R>() != nullptr) {
            throw std::logic_error("the resource is already in this world");
        }
        if (id >= held_.size()) {
            held_.resize(static_cast<std::size_t>(id) + 1);
        }
        auto owned = std::make_unique<R>(std::forward<Args>(args)...);
        R& added   = *owned;
        held_[id]  = {
             .value   = owned.release(),
             .destroy = +[](void* value) { delete static_cast<R*>(value); },
        };
        order_.push_back(id);
        return added;
    }

    template <typename R>
    [[nodiscard]] auto find() -> R* {
        const uint32 id = resource_id_of<R>();
        return id < held_.size() ? static_cast<R*>(held_[id].value) : nullptr;
    }

    template <typename R>
    [[nodiscard]] auto find() const -> const R* {
        const uint32 id = resource_id_of<R>();
        return id < held_.size() ? static_cast<const R*>(held_[id].value) : nullptr;
    }

private:
    std::vector<detail::held_resource> held_;
    std::vector<uint32> order_;
};

}  // namespace vw::ecs
