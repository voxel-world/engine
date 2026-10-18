export module vw.world:components.collider;

import std;

import vw.core;
import vw.ecs;
import :spatial;

// см. docs/ENGINE.md#коллайдер
export namespace vw::ecs {

class collider_system;

enum class collider_flags : uint8 {
    none       = 0,
    takes_hits = 1U << 0U,
    deals_hits = 1U << 1U,
    solid      = 1U << 2U,
};

[[nodiscard]] constexpr auto operator|(collider_flags a, collider_flags b) -> collider_flags {
    return static_cast<collider_flags>(std::to_underlying(a) | std::to_underlying(b));
}

[[nodiscard]] constexpr auto has_flag(collider_flags flags, collider_flags wanted) -> bool {
    return (std::to_underlying(flags) & std::to_underlying(wanted)) != 0;
}

struct collider_box final {
    std::string name;
    vec3f position{0.0f, 0.0f, 0.0f};
    quat rotation;
    vec3f size{1.0f, 1.0f, 1.0f};
    collider_flags flags = collider_flags::none;

    [[nodiscard]] auto operator==(const collider_box& other) const -> bool = default;
};

struct collider_component final {
    static constexpr std::string_view body_name = "body";

    collider_component() = default;

    explicit collider_component(std::vector<collider_box> boxes) : boxes_(std::move(boxes)) {}

    [[nodiscard]] auto get_boxes() const -> const std::vector<collider_box>& {
        return boxes_;
    }

    [[nodiscard]] auto find(std::string_view name) const -> const collider_box* {
        const auto it = std::ranges::find(boxes_, name, &collider_box::name);
        return it != boxes_.end() ? &(*it) : nullptr;
    }

    [[nodiscard]] auto get_body() const -> const collider_box* {
        const auto it = std::ranges::find_if(boxes_, [](const collider_box& box) {
            return has_flag(box.flags, collider_flags::solid);
        });
        return it != boxes_.end() ? &(*it) : nullptr;
    }

    // см. docs/world.md#проходимое-тело
    [[nodiscard]] auto is_passable() const -> bool {
        return passable_;
    }

    // см. docs/world.md#с-кем-сталкивается-тело
    [[nodiscard]] auto get_collides_with() const -> spatial_layer_mask {
        return collides_with_;
    }

private:
    friend class collider_system;

    std::vector<collider_box> boxes_;
    spatial_layer_mask collides_with_ = spatial_layer::character | spatial_layer::fixture;
    bool passable_                    = false;
};

}  // namespace vw::ecs
