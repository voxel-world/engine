export module vw.world:components.hitbox;

import std;

import vw.core;
import vw.ecs;

// см. docs/ENGINE.md#коробки-попаданий
export namespace vw::ecs {

class hitbox_system;

enum class hitbox_flags : uint8 {
    none       = 0,
    takes_hits = 1U << 0U,
    deals_hits = 1U << 1U,
};

[[nodiscard]] constexpr auto operator|(hitbox_flags a, hitbox_flags b) -> hitbox_flags {
    return static_cast<hitbox_flags>(std::to_underlying(a) | std::to_underlying(b));
}

[[nodiscard]] constexpr auto has_flag(hitbox_flags flags, hitbox_flags wanted) -> bool {
    return (std::to_underlying(flags) & std::to_underlying(wanted)) != 0;
}

struct hitbox final {
    std::string name;
    vec3f position{0.0f, 0.0f, 0.0f};
    quat rotation;
    vec3f size{1.0f, 1.0f, 1.0f};
    hitbox_flags flags = hitbox_flags::none;

    [[nodiscard]] auto operator==(const hitbox& other) const -> bool = default;
};

struct hitbox_component final {
    hitbox_component() = default;

    explicit hitbox_component(std::vector<hitbox> boxes) : boxes_(std::move(boxes)) {}

    [[nodiscard]] auto get_boxes() const -> const std::vector<hitbox>& {
        return boxes_;
    }

    [[nodiscard]] auto find(std::string_view name) const -> const hitbox* {
        const auto it = std::ranges::find(boxes_, name, &hitbox::name);
        return it != boxes_.end() ? &(*it) : nullptr;
    }

private:
    friend class hitbox_system;

    std::vector<hitbox> boxes_;
};

}  // namespace vw::ecs
