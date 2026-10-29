export module vw.world:spatial;

import std;

import vw.core;

export namespace vw::ecs {

using spatial_layer_mask = uint16;

namespace spatial_layer {

inline constexpr spatial_layer_mask none       = 0;
inline constexpr spatial_layer_mask terrain    = 1 << 0;
inline constexpr spatial_layer_mask character  = 1 << 1;
inline constexpr spatial_layer_mask prop       = 1 << 2;
inline constexpr spatial_layer_mask trigger    = 1 << 3;
inline constexpr spatial_layer_mask projectile = 1 << 4;
inline constexpr spatial_layer_mask fixture    = 1 << 5;
inline constexpr spatial_layer_mask limb       = 1 << 6;
inline constexpr spatial_layer_mask all        = 0xFFFF;

}  // namespace spatial_layer

// см. docs/ENGINE.md#камера-от-третьего-лица
struct camera_pose final {
    vec3f position{0.0f, 0.0f, 0.0f};
    float32 pitch_degrees = 0.0f;
    float32 yaw_degrees   = 0.0f;
};

}  // namespace vw::ecs
