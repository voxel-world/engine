export module vw.world:components.light;

import std;

import vw.core;
import vw.world.content;
import :ecs;

export namespace vw::ecs {

struct light_component final {
    float32 range = 8.0F;
    vec3f offset{0.0F, 0.0F, 0.0F};
    bool reserved     = false;
    bool cast_by_self = false;
};

struct light_seed_component final {
    float32 range = 0.0F;
    vec3f offset{0.0F, 0.0F, 0.0F};
};

struct blob_shadow_component final {
    float32 radius   = 12.0F;
    float32 fall     = 48.0F;
    float32 strength = 0.55F;
    vec3f anchor{0.0F, 0.0F, 0.0F};
    float32 height        = 48.0F;
    bool use_model_bounds = false;
};

struct blob_shadow_projection final {
    vec3f position;
    float32 height;
};

[[nodiscard]] inline auto blob_projection_of(
    const blob_shadow_component& blob,
    const mat4f& shown,
    const spatial::aabb* own_model_shown = nullptr
) -> blob_shadow_projection {
    const vec3f anchor = shown * blob.anchor;
    if (blob.use_model_bounds && own_model_shown != nullptr) {
        const auto& bounds = *own_model_shown;
        const auto center  = bounds.center();
        return {
            vec3f{center.x, bounds.min.y, center.z} + (anchor - (shown * vec3f{})),
            std::max(bounds.size().y, 0.0F),
        };
    }

    const vec3f vertical{shown[0, 1], shown[1, 1], shown[2, 1]};
    return {anchor, std::max(blob.height, 0.0F) * math::length(vertical)};
}

}  // namespace vw::ecs
