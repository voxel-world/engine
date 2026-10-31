export module vw.physics:walker;

import std;

import vw.core;
import :voxels;

// см. docs/architecture/world.md#мировая-сетка
export namespace vw::physics {

struct footprint {
    float32 x      = 0.0F;
    float32 z      = 0.0F;
    float32 half_x = 0.0F;
    float32 half_z = 0.0F;
};

struct footing {
    float32 stand = 0.0F;
    bool found    = false;
};

inline constexpr float32 footing_skin        = 0.01F;
inline constexpr float32 footing_reach_slack = 2.0F * footing_skin;

template <typename Solid>
concept solid_voxel_query = std::predicate<const Solid&, int32, int32, int32>;

template <solid_voxel_query Solid>
[[nodiscard]] auto footing_under(
    const Solid& solid,
    float32 voxel_size,
    const footprint& under,
    float32 feet,
    float32 step_height
) -> footing {
    const float32 reach = feet + step_height + footing_reach_slack;
    const auto highest  = static_cast<int32>(std::floor(reach / voxel_size)) - 1;
    const auto lowest =
        static_cast<int32>(std::floor((feet - (2.0F * step_height)) / voxel_size)) - 1;
    const auto first_x = static_cast<int32>(std::floor((under.x - under.half_x) / voxel_size));
    const auto last_x  = static_cast<int32>(std::ceil((under.x + under.half_x) / voxel_size)) - 1;
    const auto first_z = static_cast<int32>(std::floor((under.z - under.half_z) / voxel_size));
    const auto last_z  = static_cast<int32>(std::ceil((under.z + under.half_z) / voxel_size)) - 1;

    footing seen{};

    for (int32 vx = first_x; vx <= last_x; ++vx) {
        const float32 across =
            std::min(under.x + under.half_x, static_cast<float32>(vx + 1) * voxel_size) -
            std::max(under.x - under.half_x, static_cast<float32>(vx) * voxel_size);
        if (across <= 0.0F) {
            continue;
        }
        for (int32 vz = first_z; vz <= last_z; ++vz) {
            const float32 along =
                std::min(under.z + under.half_z, static_cast<float32>(vz + 1) * voxel_size) -
                std::max(under.z - under.half_z, static_cast<float32>(vz) * voxel_size);
            if (along <= 0.0F) {
                continue;
            }
            int32 vy   = highest;
            bool above = solid(vx, vy + 1, vz);
            while (vy >= lowest) {
                const bool here = solid(vx, vy, vz);
                if (here && !above) {
                    break;
                }
                above = here;
                --vy;
            }
            if (vy < lowest) {
                continue;
            }
            const float32 top = static_cast<float32>(vy + 1) * voxel_size;
            seen.stand        = seen.found ? std::max(seen.stand, top) : top;
            seen.found        = true;
        }
    }
    return seen;
}

template <solid_voxel_query Solid>
[[nodiscard]] auto body_fits(
    const Solid& solid,
    float32 voxel_size,
    const footprint& under,
    float32 from_height,
    float32 to_height
) -> bool {
    const auto first = [voxel_size](float32 v) {
        return static_cast<int32>(std::floor((v + footing_skin) / voxel_size));
    };
    const auto last = [voxel_size](float32 v) {
        return static_cast<int32>(std::ceil((v - footing_skin) / voxel_size)) - 1;
    };

    for (int32 vx = first(under.x - under.half_x); vx <= last(under.x + under.half_x); ++vx) {
        for (int32 vz = first(under.z - under.half_z); vz <= last(under.z + under.half_z); ++vz) {
            for (int32 vy = first(from_height); vy <= last(to_height); ++vy) {
                if (solid(vx, vy, vz)) {
                    return false;
                }
            }
        }
    }
    return true;
}

inline constexpr int32 max_collision_iterations = 4;
inline constexpr float32 max_substep_voxels     = 0.5F;
inline constexpr float32 ride_drop_slack        = 0.05F;
inline constexpr float32 ride_climb_slack       = 0.01F;
inline constexpr float32 ride_look_past         = 0.02F;
inline constexpr std::size_t ride_crossings     = 12;
inline constexpr float32 longest_leg_share      = 0.75F;

struct box_slide final {
    vec3f centre{0.0F, 0.0F, 0.0F};
    bool grounded = false;
};

// см. docs/architecture/game-controls.md#ввод-движение-и-камера
[[nodiscard]] auto slide_box(
    const voxel_field& voxels, vec3f centre, const vec3f& half, vec3f& velocity
) -> box_slide;

struct walker_box final {
    vec3f extents{1.0F, 1.0F, 1.0F};
    vec3f offset{0.0F, 0.0F, 0.0F};
};

struct walker_gait final {
    float32 leg_voxels      = 0.0F;
    float32 step_hop_voxels = 0.0F;
    float32 rise_speed      = 0.0F;
    float32 sink_speed      = 0.0F;
    float32 move_speed      = 0.0F;
    float32 lead_voxels     = 0.0F;
};

struct walker_state final {
    vec3f position{0.0F, 0.0F, 0.0F};
    vec3f velocity{0.0F, 0.0F, 0.0F};
    bool riding = false;
};

struct ride_probe final {
    vec3f ahead_corner{0.0F, 0.0F, 0.0F};
    vec3f behind_corner{0.0F, 0.0F, 0.0F};
    vec3f size{0.0F, 0.0F, 0.0F};
    bool looks_ahead  = false;
    bool looks_behind = false;
};

// см. docs/architecture/game-controls.md#ввод-движение-и-камера
[[nodiscard]] auto walk(
    const voxel_field& voxels,
    const walker_box& shape,
    const walker_gait& gait,
    walker_state& state,
    float32 dt
) -> ride_probe;

}  // namespace vw::physics
