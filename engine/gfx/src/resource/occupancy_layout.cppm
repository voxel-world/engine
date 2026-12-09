export module vw.gfx:resource.occupancy_layout;

import std;

import vw.core;

export namespace vw::gfx {

struct occupancy_clipmap_layout {
    static constexpr int32 level_count  = 3;
    static constexpr int32 chunk_voxels = 64;
    static constexpr int32 chunk_shift  = 6;
    static constexpr std::array<vec3i, level_count> window_chunks_at{{
        {16, 16, 16},
        {16, 16, 16},
        {16, 16, 16},
    }};

    [[nodiscard]] static constexpr auto window_chunks(
        int32 level
    ) -> vec3i {
        return window_chunks_at[static_cast<std::size_t>(level)];
    }

    [[nodiscard]] static constexpr auto bricks_per_chunk(
        int32 level
    ) -> int32 {
        return (chunk_voxels / 2) >> level;
    }

    [[nodiscard]] static constexpr auto texture_extent(
        int32 level
    ) -> vec3i {
        const vec3i window = window_chunks(level);
        const int32 across = bricks_per_chunk(level);
        return {window.x * across, window.y * across, window.z * across};
    }

    [[nodiscard]] static constexpr auto cell_voxels(
        int32 level
    ) -> int32 {
        return 1 << level;
    }

    [[nodiscard]] static constexpr auto slot_count(
        int32 level
    ) -> int32 {
        const vec3i window = window_chunks(level);
        return window.x * window.y * window.z;
    }

    [[nodiscard]] static constexpr auto first_valid_bit(
        int32 level
    ) -> int32 {
        int32 bit = 0;
        for (int32 finer = 0; finer < level; ++finer) {
            bit += slot_count(finer);
        }
        return bit;
    }

    [[nodiscard]] static constexpr auto fits_a_torus(
        int32 level
    ) -> bool {
        const vec3i extent = texture_extent(level);
        return std::has_single_bit(static_cast<uint32>(extent.x)) &&
            std::has_single_bit(static_cast<uint32>(extent.y)) &&
            std::has_single_bit(static_cast<uint32>(extent.z));
    }

    static constexpr int32 valid_bit_count  = 4096 + 4096 + 4096;
    static constexpr int32 valid_word_count = valid_bit_count / 32;
};

static_assert(
    occupancy_clipmap_layout::first_valid_bit(occupancy_clipmap_layout::level_count) ==
    occupancy_clipmap_layout::valid_bit_count
);
static_assert(occupancy_clipmap_layout::fits_a_torus(0));
static_assert(occupancy_clipmap_layout::fits_a_torus(1));
static_assert(occupancy_clipmap_layout::fits_a_torus(2));

[[nodiscard]] constexpr auto occupancy_chunk_of(
    vec3i position
) -> vec3i {
    constexpr int32 shift = occupancy_clipmap_layout::chunk_shift;
    return {position.x >> shift, position.y >> shift, position.z >> shift};
}

[[nodiscard]] constexpr auto occupancy_window_origin(
    vec3i centre_voxel, int32 level
) -> vec3i {
    constexpr int32 half_chunk = occupancy_clipmap_layout::chunk_voxels / 2;
    const vec3i window         = occupancy_clipmap_layout::window_chunks(level);

    const vec3i nearest_corner = occupancy_chunk_of(
        {centre_voxel.x + half_chunk, centre_voxel.y + half_chunk, centre_voxel.z + half_chunk}
    );
    return {
        nearest_corner.x - (window.x / 2),
        nearest_corner.y - (window.y / 2),
        nearest_corner.z - (window.z / 2)
    };
}

[[nodiscard]] constexpr auto occupancy_window_holds(
    vec3i chunk, vec3i origin, int32 level
) -> bool {
    const vec3i window = occupancy_clipmap_layout::window_chunks(level);
    return chunk.x >= origin.x && chunk.x < origin.x + window.x && chunk.y >= origin.y &&
        chunk.y < origin.y + window.y && chunk.z >= origin.z && chunk.z < origin.z + window.z;
}

[[nodiscard]] constexpr auto occupancy_slot_of(
    vec3i chunk, int32 level
) -> vec3i {
    const vec3i window = occupancy_clipmap_layout::window_chunks(level);
    return {chunk.x & (window.x - 1), chunk.y & (window.y - 1), chunk.z & (window.z - 1)};
}

[[nodiscard]] constexpr auto occupancy_slot_index(
    vec3i slot, int32 level
) -> int32 {
    const vec3i window = occupancy_clipmap_layout::window_chunks(level);
    return slot.x + (window.x * (slot.y + (window.y * slot.z)));
}

[[nodiscard]] constexpr auto occupancy_brick_bit(
    vec3i cell
) -> uint32 {
    return static_cast<uint32>((cell.x & 1) | ((cell.y & 1) << 1) | ((cell.z & 1) << 2));
}

struct occupancy_hit {
    vec3i position{};
    int32 level      = 0;
    int32 entry_axis = -1;
    float32 distance = 0.0F;
    uint32 steps     = 0;
};

inline constexpr uint32 occupancy_march_step_limit = 192;
inline constexpr float32 occupancy_march_nudge     = 1.0e-3F;

template <typename BrickAt>
[[nodiscard]] auto march_occupancy(
    vec3i base_chunk,
    const vec3f& origin,
    const vec3f& direction,
    float32 max_distance,
    int32 finest_level,
    BrickAt&& brick_at
) -> std::optional<occupancy_hit> {
    constexpr float32 never = 1.0e30F;

    const vec3i base_voxel{
        base_chunk.x << occupancy_clipmap_layout::chunk_shift,
        base_chunk.y << occupancy_clipmap_layout::chunk_shift,
        base_chunk.z << occupancy_clipmap_layout::chunk_shift,
    };

    float32 travelled = 0.0F;
    int32 entry_axis  = -1;

    for (uint32 step = 0; step < occupancy_march_step_limit; ++step) {
        const vec3f at{
            origin.x + (direction.x * travelled),
            origin.y + (direction.y * travelled),
            origin.z + (direction.z * travelled),
        };
        const vec3i local{
            static_cast<int32>(std::floor(at.x)),
            static_cast<int32>(std::floor(at.y)),
            static_cast<int32>(std::floor(at.z)),
        };
        const vec3i position{
            base_voxel.x + local.x, base_voxel.y + local.y, base_voxel.z + local.z
        };

        int32 finest = -1;
        for (int32 level = finest_level; level < occupancy_clipmap_layout::level_count; ++level) {
            if (brick_at(position, level).has_value()) {
                finest = level;
                break;
            }
        }

        float32 box = static_cast<float32>(occupancy_clipmap_layout::chunk_voxels);
        if (finest >= 0) {
            bool crossed = false;
            for (int32 level = occupancy_clipmap_layout::level_count - 1; level > finest; --level) {
                const std::optional<uint8> coarse = brick_at(position, level);
                if (coarse.has_value() && *coarse == 0) {
                    box     = static_cast<float32>(2 << level);
                    crossed = true;
                    break;
                }
            }

            if (!crossed) {
                const uint8 brick = *brick_at(position, finest);
                const vec3i cell{position.x >> finest, position.y >> finest, position.z >> finest};
                if (brick == 0) {
                    box = static_cast<float32>(2 << finest);
                } else if (((brick >> occupancy_brick_bit(cell)) & 1U) != 0) {
                    return occupancy_hit{
                        .position   = position,
                        .level      = finest,
                        .entry_axis = entry_axis,
                        .distance   = travelled,
                        .steps      = step,
                    };
                } else {
                    box = static_cast<float32>(1 << finest);
                }
            }
        }

        float32 leaves_at = never;
        for (int32 axis = 0; axis < 3; ++axis) {
            const float32 along = direction[static_cast<std::size_t>(axis)];
            if (along == 0.0F) {
                continue;
            }

            const float32 low  = std::floor(at[static_cast<std::size_t>(axis)] / box) * box;
            const float32 wall = along > 0.0F ? low + box : low;

            const float32 reaches = (wall - origin[static_cast<std::size_t>(axis)]) / along;
            if (reaches < leaves_at) {
                leaves_at  = reaches;
                entry_axis = axis;
            }
        }

        travelled = std::max(leaves_at, travelled) + occupancy_march_nudge;
        if (travelled > max_distance) {
            return std::nullopt;
        }
    }

    return std::nullopt;
}

namespace voxel_ray_surface {

inline constexpr uint32 sways    = 1U << 0U;
inline constexpr uint32 off_grid = 1U << 1U;

}  // namespace voxel_ray_surface

inline constexpr float32 voxel_ray_lift        = 0.02F;
inline constexpr float32 voxel_ray_lift_growth = 2.0e-4F;
inline constexpr float32 voxel_ray_snap        = 0.04F;
inline constexpr float32 voxel_ray_axial       = 0.999F;
inline constexpr float32 voxel_ray_sway_skip   = 1.5F;
inline constexpr vec3f voxel_ray_reach{416.0F, 480.0F, 416.0F};
inline constexpr vec3f voxel_ray_fade{32.0F, 16.0F, 32.0F};

struct voxel_ray {
    vec3f origin;
    float32 skip = 0.0F;
};

[[nodiscard]] inline auto voxel_ray_from(
    const vec3f& voxels, const vec3f& normal, float32 eye_distance, uint32 surface
) -> voxel_ray {
    const vec3f along{std::abs(normal.x), std::abs(normal.y), std::abs(normal.z)};
    const std::size_t axis =
        along.x > along.y ? (along.x > along.z ? 0 : 2) : (along.y > along.z ? 1 : 2);

    vec3f at = voxels;
    if ((surface & voxel_ray_surface::off_grid) == 0 && along[axis] > voxel_ray_axial) {
        const float32 plane = std::round(at[axis]);
        if (std::abs(at[axis] - plane) < voxel_ray_snap) {
            at[axis] = plane;
        }
    }

    const float32 lift = voxel_ray_lift + (eye_distance * voxel_ray_lift_growth);
    return voxel_ray{
        .origin =
            vec3f{at.x + (normal.x * lift), at.y + (normal.y * lift), at.z + (normal.z * lift)},
        .skip = (surface & voxel_ray_surface::sways) != 0 ? voxel_ray_sway_skip : 0.0F,
    };
}

[[nodiscard]] inline auto voxel_ray_zone(
    const vec3f& voxels, const vec3f& eye
) -> float32 {
    float32 zone = 1.0F;
    for (std::size_t axis = 0; axis < 3; ++axis) {
        const float32 apart = std::abs(voxels[axis] - eye[axis]);
        zone *= std::clamp((voxel_ray_reach[axis] - apart) / voxel_ray_fade[axis], 0.0F, 1.0F);
    }
    return zone;
}

[[nodiscard]] inline auto voxel_ray_turned(
    const vec3f& axis, const vec3f& local
) -> vec3f {
    const vec3f helper =
        std::abs(axis.y) < 0.99F ? vec3f{0.0F, 1.0F, 0.0F} : vec3f{1.0F, 0.0F, 0.0F};
    const vec3f across = math::normalize(math::cross(helper, axis));
    const vec3f upward = math::cross(axis, across);
    return vec3f{
        (across.x * local.x) + (upward.x * local.y) + (axis.x * local.z),
        (across.y * local.x) + (upward.y * local.y) + (axis.y * local.z),
        (across.z * local.x) + (upward.z * local.y) + (axis.z * local.z),
    };
}

inline constexpr float32 voxel_ray_tau = 6.28318530718F;

[[nodiscard]] inline auto disc_direction(
    const vec3f& axis, float32 cos_radius, vec2f xi
) -> vec3f {
    const float32 cos_theta = 1.0F - (xi.x * (1.0F - cos_radius));
    const float32 sin_theta = std::sqrt(std::max(1.0F - (cos_theta * cos_theta), 0.0F));
    const float32 phi       = voxel_ray_tau * xi.y;
    return voxel_ray_turned(
        axis, vec3f{std::cos(phi) * sin_theta, std::sin(phi) * sin_theta, cos_theta}
    );
}

[[nodiscard]] inline auto cosine_direction(
    const vec3f& normal, vec2f xi
) -> vec3f {
    const float32 radius = std::sqrt(xi.x);
    const float32 phi    = voxel_ray_tau * xi.y;
    const float32 up     = std::sqrt(std::max(1.0F - xi.x, 0.0F));
    return voxel_ray_turned(normal, vec3f{std::cos(phi) * radius, std::sin(phi) * radius, up});
}

template <typename BrickAt>
[[nodiscard]] auto trace_voxel_ray(
    vec3i base_chunk,
    const voxel_ray& ray,
    const vec3f& direction,
    float32 reach,
    BrickAt&& brick_at
) -> std::optional<float32> {
    if (reach <= ray.skip) {
        return std::nullopt;
    }

    const vec3f start{
        ray.origin.x + (direction.x * ray.skip),
        ray.origin.y + (direction.y * ray.skip),
        ray.origin.z + (direction.z * ray.skip),
    };
    const std::optional<occupancy_hit> hit = march_occupancy(
        base_chunk, start, direction, reach - ray.skip, 0, std::forward<BrickAt>(brick_at)
    );
    if (!hit.has_value()) {
        return std::nullopt;
    }
    return hit->distance + ray.skip;
}

}  // namespace vw::gfx
