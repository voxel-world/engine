export module vw.world:components.collider;

import std;

import vw.core;
import vw.ecs;
import :spatial;

// см. docs/architecture/game-combat.md#игра-и-бой
export namespace vw::ecs {

struct collider_box final {
    std::string name;
    vec3f position{0.0f, 0.0f, 0.0f};
    quat rotation;
    vec3f size{1.0f, 1.0f, 1.0f};
    layer_mask layers = spatial_layer::none;

    [[nodiscard]] auto operator==(const collider_box& other) const -> bool = default;
};

struct collider_component final {
    static constexpr std::string_view body_name = "body";

    [[nodiscard]] auto find(std::string_view name) const -> const collider_box* {
        const auto it = std::ranges::find(boxes, name, &collider_box::name);
        return it != boxes.end() ? &(*it) : nullptr;
    }

    [[nodiscard]] auto body() const -> const collider_box* {
        const auto it = std::ranges::find_if(boxes, [](const collider_box& box) {
            return (box.layers & spatial_layer::solid) != 0;
        });
        return it != boxes.end() ? &(*it) : nullptr;
    }

    auto add_box(const collider_box& box) -> void {
        if (find(box.name) == nullptr) {
            boxes.push_back(box);
        }
    }

    auto set_box(std::string_view name, const collider_box& box) -> void {
        const auto it    = std::ranges::find(boxes, name, &collider_box::name);
        const bool taken = box.name != name && find(box.name) != nullptr;
        if (it != boxes.end() && !taken) {
            *it = box;
        }
    }

    auto remove_box(std::string_view name) -> void {
        std::erase_if(boxes, [&](const collider_box& box) { return box.name == name; });
    }

    // см. docs/architecture/game-combat.md#игра-и-бой
    auto set_body(const vec3f& size, const vec3f& centre) -> void {
        const auto it = std::ranges::find(boxes, body_name, &collider_box::name);
        collider_box made{
            .name     = std::string{body_name},
            .position = centre,
            .size     = size,
            .layers   = spatial_layer::solid,
        };
        if (it != boxes.end()) {
            made.rotation = it->rotation;
            made.layers   = it->layers | spatial_layer::solid;
            *it           = std::move(made);
        } else {
            boxes.push_back(std::move(made));
        }
    }

    std::vector<collider_box> boxes;
    // см. docs/architecture/world.md#мировая-сетка
    layer_mask collides_with = spatial_layer::character | spatial_layer::fixture;
    // см. docs/architecture/world.md#мировая-сетка
    bool passable = false;
};

}  // namespace vw::ecs
