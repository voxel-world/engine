module vw.physics;

import std;
import vw.core;

namespace vw::physics {

auto slide_box(
    const voxel_field& voxels, vec3f centre, const vec3f& half, vec3f& velocity
) -> box_slide {
    const float32 vs = voxels.cell_units();
    bool grounded    = false;

    const auto holds = [&voxels](int32 vx, int32 vy, int32 vz) -> bool {
        return voxels.solid_at({vx, vy, vz});
    };

    for (int32 iter = 0; iter < max_collision_iterations; ++iter) {
        const vec3f low  = centre - half;
        const vec3f high = centre + half;

        const auto min_vx = static_cast<int32>(std::floor(low.x / vs));
        const auto min_vy = static_cast<int32>(std::floor(low.y / vs));
        const auto min_vz = static_cast<int32>(std::floor(low.z / vs));
        const auto max_vx = static_cast<int32>(std::floor(high.x / vs));
        const auto max_vy = static_cast<int32>(std::floor(high.y / vs));
        const auto max_vz = static_cast<int32>(std::floor(high.z / vs));

        float32 min_penetration = std::numeric_limits<float32>::max();
        vec3f push_direction{0.0f, 0.0f, 0.0f};
        bool found_collision = false;

        for (int32 vx = min_vx; vx <= max_vx; ++vx) {
            for (int32 vy = min_vy; vy <= max_vy; ++vy) {
                for (int32 vz = min_vz; vz <= max_vz; ++vz) {
                    if (!holds(vx, vy, vz)) {
                        continue;
                    }

                    const vec3f voxel_min{
                        static_cast<float32>(vx) * vs,
                        static_cast<float32>(vy) * vs,
                        static_cast<float32>(vz) * vs
                    };
                    const vec3f voxel_max{voxel_min.x + vs, voxel_min.y + vs, voxel_min.z + vs};

                    const float32 overlap_x =
                        std::min(high.x, voxel_max.x) - std::max(low.x, voxel_min.x);
                    const float32 overlap_y =
                        std::min(high.y, voxel_max.y) - std::max(low.y, voxel_min.y);
                    const float32 overlap_z =
                        std::min(high.z, voxel_max.z) - std::max(low.z, voxel_min.z);

                    if (overlap_x <= 0.0f || overlap_y <= 0.0f || overlap_z <= 0.0f) {
                        continue;
                    }

                    const vec3f voxel_centre = (voxel_min + voxel_max) * 0.5f;
                    const vec3f dir          = centre - voxel_centre;

                    const int32 out_x = dir.x >= 0.0f ? 1 : -1;
                    const int32 out_y = dir.y >= 0.0f ? 1 : -1;
                    const int32 out_z = dir.z >= 0.0f ? 1 : -1;

                    const bool open_x = !holds(vx + out_x, vy, vz);
                    const bool open_y = !holds(vx, vy + out_y, vz);
                    const bool open_z = !holds(vx, vy, vz + out_z);
                    const bool buried = !open_x && !open_y && !open_z;

                    constexpr float32 no_way = std::numeric_limits<float32>::max();
                    const float32 cost_x     = open_x || buried ? overlap_x : no_way;
                    const float32 cost_y     = open_y || buried ? overlap_y : no_way;
                    const float32 cost_z     = open_z || buried ? overlap_z : no_way;

                    vec3f push{0.0f, 0.0f, 0.0f};
                    float32 penetration = 0.0f;

                    if (cost_x <= cost_y && cost_x <= cost_z) {
                        penetration = overlap_x;
                        push.x      = static_cast<float32>(out_x);
                    } else if (cost_y <= cost_x && cost_y <= cost_z) {
                        penetration = overlap_y;
                        push.y      = static_cast<float32>(out_y);
                    } else {
                        penetration = overlap_z;
                        push.z      = static_cast<float32>(out_z);
                    }

                    if (penetration < min_penetration) {
                        min_penetration = penetration;
                        push_direction  = push;
                        found_collision = true;
                    }
                }
            }
        }

        if (!found_collision) {
            break;
        }

        centre = centre + push_direction * min_penetration;

        const float32 into = math::dot(velocity, push_direction);
        if (into < 0.0f) {
            velocity = velocity - push_direction * into;
        }

        if (push_direction.y > 0.7f && velocity.y <= 0.0f) {
            grounded = true;
        }
    }

    return {.centre = centre, .grounded = grounded};
}

auto walk(
    const voxel_field& voxels,
    const walker_box& shape,
    const walker_gait& gait,
    walker_state& state,
    float32 dt
) -> ride_probe {
    const float32 voxel_size = voxels.cell_units();
    const auto solid         = [&voxels](int32 vx, int32 vy, int32 vz) -> bool {
        return voxels.solid_at({vx, vy, vz});
    };

    vec3f& velocity = state.velocity;

    const vec3f half         = shape.extents * 0.5f;
    const float32 height     = shape.extents.y;
    const float32 leg        = std::min(gait.leg_voxels * voxel_size, height * longest_leg_share);
    const float32 feet_below = half.y - shape.offset.y;
    const bool may_climb     = gait.step_hop_voxels > 0.0f;
    const float32 rise       = gait.rise_speed;
    const float32 sink       = gait.sink_speed;

    const vec3f wish{velocity.x, 0.0f, velocity.z};
    const float32 wish_speed = math::length(wish);
    const float32 pace =
        gait.move_speed > 0.0f ? std::clamp(wish_speed / gait.move_speed, 0.0f, 1.0f) : 0.0f;
    const float32 lead  = gait.lead_voxels * voxel_size * pace;
    const vec3f heading = wish_speed > 1.0f ? wish * (1.0f / wish_speed) : vec3f{0.0f, 0.0f, 0.0f};

    const auto under = [&](float32 x, float32 z) {
        return footprint{
            .x = x + shape.offset.x, .z = z + shape.offset.z, .half_x = half.x, .half_z = half.z
        };
    };

    struct ground {
        float32 stand = 0.0f;
        float32 ride  = 0.0f;
        bool found    = false;
    };
    const auto ground_at = [&](float32 x, float32 z, float32 feet) -> ground {
        const auto here = footing_under(solid, voxel_size, under(x, z), feet, leg);
        if (!here.found) {
            return {};
        }

        float32 ride = here.stand;
        if (lead <= ride_look_past) {
            return {.stand = here.stand, .ride = ride, .found = true};
        }
        for (const float32 way : {1.0f, -1.0f}) {
            if (way > 0.0f && !may_climb) {
                continue;
            }
            const float32 along_x = heading.x * way;
            const float32 along_z = heading.z * way;

            std::array<float32, ride_crossings> crossings{};
            std::size_t count  = 0;
            const auto collect = [&](float32 centre, float32 half_width, float32 along) {
                if (std::abs(along) < 1.0e-4f) {
                    return;
                }
                const float32 edge = centre + (along > 0.0f ? half_width : -half_width);
                float32 wall       = along > 0.0f ?
                          std::ceil((edge - ride_look_past) / voxel_size) * voxel_size :
                          std::floor((edge + ride_look_past) / voxel_size) * voxel_size;
                for (; count < crossings.size(); wall += along > 0.0f ? voxel_size : -voxel_size) {
                    const float32 reached = std::max((wall - edge) / along, 0.0f);
                    if (reached > lead) {
                        break;
                    }
                    crossings[count++] = reached;
                }
            };
            collect(x + shape.offset.x, half.x, along_x);
            collect(z + shape.offset.z, half.z, along_z);

            for (std::size_t at = 0; at < count; ++at) {
                const float32 gone = crossings[at] + ride_look_past;
                const auto spot    = under(x + (along_x * gone), z + (along_z * gone));
                const auto there   = footing_under(solid, voxel_size, spot, feet, leg);
                if (!there.found || there.stand > here.stand + leg + footing_reach_slack) {
                    continue;
                }
                const float32 lifted = there.stand - (leg * crossings[at] / lead);
                if (lifted > ride &&
                    (way < 0.0f ||
                     body_fits(solid, voxel_size, spot, there.stand + leg, there.stand + height))) {
                    ride = lifted;
                }
            }
        }
        return {.stand = here.stand, .ride = ride, .found = true};
    };

    float32 x    = state.position.x;
    float32 z    = state.position.z;
    float32 feet = state.position.y - feet_below;
    bool riding  = state.riding && velocity.y <= 0.0f;

    const auto substeps = std::max(
        1,
        static_cast<int32>(
            std::ceil(math::length(velocity * dt) / (voxel_size * max_substep_voxels))
        )
    );
    const float32 sub_dt = dt / static_cast<float32>(substeps);
    const auto towards   = [&](float32 now, float32 goal) {
        return now + std::clamp(goal - now, -sink * sub_dt, rise * sub_dt);
    };

    for (int32 sub = 0; sub < substeps; ++sub) {
        if (riding) {
            const float32 wanted_x = velocity.x * sub_dt;
            const float32 wanted_z = velocity.z * sub_dt;
            const std::array<std::pair<float32, float32>, 3> tries{
                std::pair{wanted_x, wanted_z}, std::pair{wanted_x, 0.0f}, std::pair{0.0f, wanted_z}
            };

            bool moved = false;
            for (const auto& [move_x, move_z] : tries) {
                if (moved || (move_x == 0.0f && move_z == 0.0f)) {
                    continue;
                }
                const auto there    = ground_at(x + move_x, z + move_z, feet);
                const bool off      = !there.found || there.ride < feet - leg - ride_drop_slack;
                const float32 stood = off ? feet : towards(feet, there.ride);

                if (!off && there.stand > stood + ride_climb_slack) {
                    continue;
                }
                if (!off && !may_climb && there.stand > feet + ride_climb_slack) {
                    continue;
                }
                if (!body_fits(
                        solid,
                        voxel_size,
                        under(x + move_x, z + move_z),
                        stood + leg,
                        stood + height
                    )) {
                    continue;
                }

                x += move_x;
                z += move_z;
                feet = stood;
                if (move_x == 0.0f) {
                    velocity.x = 0.0f;
                }
                if (move_z == 0.0f) {
                    velocity.z = 0.0f;
                }
                riding = !off;
                moved  = true;
            }

            if (!moved) {
                velocity.x = 0.0f;
                velocity.z = 0.0f;

                const auto here = ground_at(x, z, feet);
                if (!here.found || here.ride < feet - leg - ride_drop_slack) {
                    riding = false;
                } else {
                    const float32 stood = towards(feet, here.ride);
                    if (stood <= feet ||
                        body_fits(solid, voxel_size, under(x, z), stood + leg, stood + height)) {
                        feet = stood;
                    }
                }
            }
            velocity.y = 0.0f;
        } else {
            const vec3f centre{
                x + shape.offset.x + (velocity.x * sub_dt),
                feet + half.y + (velocity.y * sub_dt),
                z + shape.offset.z + (velocity.z * sub_dt)
            };

            const box_slide slid = slide_box(voxels, centre, half, velocity);
            x                    = slid.centre.x - shape.offset.x;
            z                    = slid.centre.z - shape.offset.z;
            feet                 = slid.centre.y - half.y;

            if (slid.grounded) {
                riding     = true;
                velocity.y = 0.0f;
            }
        }
    }

    const bool looking = riding && lead > ride_look_past;
    const vec3f reach{heading.x * lead, 0.0f, heading.z * lead};
    const vec3f corner{x + shape.offset.x - half.x, feet - leg, z + shape.offset.z - half.z};

    state.position = {x, feet + feet_below, z};
    state.riding   = riding;
    return {
        .ahead_corner  = corner + reach,
        .behind_corner = corner - reach,
        .size          = {shape.extents.x, 2.0f * leg, shape.extents.z},
        .looks_ahead   = looking && may_climb,
        .looks_behind  = looking,
    };
}

}  // namespace vw::physics
