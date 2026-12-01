module vw.sculptor.clipboard;

import std;
import vw.core;

namespace vw::sculptor {
auto contains(
    const content::voxel_bounds& box, vec3i pos
) -> bool {
    return pos.x >= box.min.x && pos.x <= box.max.x && pos.y >= box.min.y && pos.y <= box.max.y &&
        pos.z >= box.min.z && pos.z <= box.max.z;
}

auto clamped(
    const content::voxel_bounds& region, vec3i size
) -> std::optional<content::voxel_bounds> {
    content::voxel_bounds result;
    for (std::size_t i = 0; i < 3; ++i) {
        result.min[i] = std::max(region.min[i], 0);
        result.max[i] = std::min(region.max[i], size[i] - 1);
        if (result.max[i] < result.min[i]) {
            return std::nullopt;
        }
    }
    return result;
}

auto copied(
    content::model_view source, const content::voxel_bounds& region
) -> voxel_clip {
    const auto inside = clamped(region, source.size());
    if (!inside) {
        return voxel_clip{};
    }

    voxel_clip clip;
    clip.size                  = inside->size();
    clip.corner_from_pivot     = vec3f(inside->min) - source.pivot();
    clip.world_units_per_voxel = source.world_units_per_voxel();
    clip.voxels.resize(static_cast<std::size_t>(clip.size.x * clip.size.y * clip.size.z));
    clip.states.resize(clip.voxels.size());

    vec3i at;
    for (at.x = 0; at.x < clip.size.x; ++at.x) {
        for (at.y = 0; at.y < clip.size.y; ++at.y) {
            for (at.z = 0; at.z < clip.size.z; ++at.z) {
                clip.voxels[clip.index_of(at)] = source.voxel_at(at + inside->min);
                clip.states[clip.index_of(at)] = source.state_at(
                    {at.x + inside->min.x, at.y + inside->min.y, at.z + inside->min.z}
                );
            }
        }
    }

    return clip;
}

auto erased(
    content::model_view source, const content::voxel_bounds& region
) -> std::expected<content::model_draft, content::model_error> {
    const auto size = source.size();
    auto result     = content::model_draft::create(size, source.world_units_per_voxel());
    if (!result)
        return std::unexpected(result.error());

    vec3i at;
    for (at.x = 0; at.x < size.x; ++at.x) {
        for (at.y = 0; at.y < size.y; ++at.y) {
            for (at.z = 0; at.z < size.z; ++at.z) {
                if (contains(region, at)) {
                    continue;
                }

                static_cast<void>(result->set_voxel(at, source.voxel_at(at)));
                static_cast<void>(result->set_state(at, source.state_at(at)));
            }
        }
    }

    if (const auto moved = result->set_pivot(source.pivot()); !moved)
        return std::unexpected(moved.error());

    return result;
}

auto filled(
    content::model_view source, const content::voxel_bounds& region, voxel value, fill_scope scope
) -> std::expected<content::model_draft, content::model_error> {
    const auto size = source.size();
    auto result     = content::model_draft::create(size, source.world_units_per_voxel());
    if (!result)
        return std::unexpected(result.error());

    vec3i at;
    for (at.x = 0; at.x < size.x; ++at.x) {
        for (at.y = 0; at.y < size.y; ++at.y) {
            for (at.z = 0; at.z < size.z; ++at.z) {
                auto cell = source.voxel_at(at);

                const bool takes =
                    contains(region, at) && (scope == fill_scope::every_cell || !cell.is_empty());
                if (takes) {
                    cell =
                        scope == fill_scope::solid_only ? voxel{value.color, cell.material} : value;
                }

                static_cast<void>(result->set_voxel(at, cell));
                static_cast<void>(result->set_state(
                    at, cell == source.voxel_at(at) ? source.state_at(at) : voxel_state{}
                ));
            }
        }
    }

    if (const auto moved = result->set_pivot(source.pivot()); !moved)
        return std::unexpected(moved.error());

    return result;
}

auto occupied_bounds(
    const voxel_clip& clip
) -> std::optional<content::voxel_bounds> {
    content::voxel_bounds bounds{.min = clip.size, .max = vec3i{-1, -1, -1}};

    vec3i at;
    for (at.x = 0; at.x < clip.size.x; ++at.x) {
        for (at.y = 0; at.y < clip.size.y; ++at.y) {
            for (at.z = 0; at.z < clip.size.z; ++at.z) {
                if (clip.at(at).is_empty()) {
                    continue;
                }

                for (std::size_t i = 0; i < 3; ++i) {
                    bounds.min[i] = std::min(bounds.min[i], at[i]);
                    bounds.max[i] = std::max(bounds.max[i], at[i]);
                }
            }
        }
    }

    if (bounds.max.x < bounds.min.x) {
        return std::nullopt;
    }

    return bounds;
}

auto paste_origin(
    content::model_view target, const voxel_clip& clip
) -> vec3i {
    const auto corner = target.pivot() + clip.corner_from_pivot;
    return vec3i{
        static_cast<int32>(std::lround(corner.x)),
        static_cast<int32>(std::lround(corner.y)),
        static_cast<int32>(std::lround(corner.z)),
    };
}

auto pasted(
    content::model_view target, const voxel_clip& clip, vec3i origin, paste_mode mode
) -> std::expected<content::model_draft, content::model_error> {
    const auto target_size = target.size();
    const auto target_box  = content::voxel_bounds{
         .min = vec3i{0, 0, 0},
         .max = vec3i{target_size.x - 1, target_size.y - 1, target_size.z - 1},
    };
    for (std::size_t axis = 0; axis < 3; ++axis) {
        const auto upper = static_cast<int64>(origin[axis]) + clip.size[axis] - 1;
        if (upper < std::numeric_limits<int32>::min() || upper > std::numeric_limits<int32>::max())
            return std::unexpected(content::model_error::invalid_extents);
    }
    const auto clip_box = content::voxel_bounds{
        .min = origin,
        .max = vec3i{
            static_cast<int32>(static_cast<int64>(origin.x) + clip.size.x - 1),
            static_cast<int32>(static_cast<int64>(origin.y) + clip.size.y - 1),
            static_cast<int32>(static_cast<int64>(origin.z) + clip.size.z - 1)
        },
    };

    auto grown       = target_box;
    const auto solid = occupied_bounds(clip);
    if (solid) {
        for (std::size_t i = 0; i < 3; ++i) {
            grown.min[i] = std::min(grown.min[i], origin[i] + solid->min[i]);
            grown.max[i] = std::max(grown.max[i], origin[i] + solid->max[i]);
        }
    }

    for (std::size_t i = 0; i < 3; ++i) {
        if (static_cast<int64>(grown.max[i]) - grown.min[i] + 1 > 64)
            return std::unexpected(content::model_error::invalid_extents);
    }
    const auto new_size = grown.size();
    auto result         = content::model_draft::create(new_size, target.world_units_per_voxel());
    if (!result)
        return std::unexpected(result.error());

    vec3i at;
    for (at.x = 0; at.x < new_size.x; ++at.x) {
        for (at.y = 0; at.y < new_size.y; ++at.y) {
            for (at.z = 0; at.z < new_size.z; ++at.z) {
                const auto in_target =
                    vec3i{at.x + grown.min.x, at.y + grown.min.y, at.z + grown.min.z};

                voxel value;
                voxel_state state;
                bool taken = false;

                if (!clip.empty() && contains(clip_box, in_target)) {
                    const vec3i from{
                        in_target.x - origin.x, in_target.y - origin.y, in_target.z - origin.z
                    };
                    value = clip.at(from);
                    state = clip.state_at(from);
                    taken = mode == paste_mode::replace || !value.is_empty();
                }

                if (!taken && contains(target_box, in_target)) {
                    value = target.voxel_at(in_target);
                    state = target.state_at(in_target);
                } else if (!taken) {
                    value = {};
                    state = {};
                }

                static_cast<void>(result->set_voxel(at, value));
                static_cast<void>(result->set_state(at, state));
            }
        }
    }

    if (const auto moved = result->set_pivot(target.pivot() - vec3f(grown.min)); !moved)
        return std::unexpected(moved.error());

    return result;
}

auto reoriented(
    const voxel_clip& source, const content::voxel_orientation& how
) -> voxel_clip {
    voxel_clip result;
    for (std::size_t i = 0; i < 3; ++i) {
        result.size[i] = source.size[static_cast<std::size_t>(how.source_axis[i])];
    }

    const auto shrink        = vec3f(source.size) - vec3f(result.size);
    result.corner_from_pivot = source.corner_from_pivot + shrink * 0.5F;
    result.voxels.resize(source.voxels.size());
    result.states.resize(source.voxels.size());
    result.world_units_per_voxel = source.world_units_per_voxel;

    vec3i at;
    for (at.x = 0; at.x < result.size.x; ++at.x) {
        for (at.y = 0; at.y < result.size.y; ++at.y) {
            for (at.z = 0; at.z < result.size.z; ++at.z) {
                result.voxels[result.index_of(at)] = source.at(how.source_at(at, source.size));
                result.states[result.index_of(at)] =
                    source.state_at(how.source_at(at, source.size));
            }
        }
    }

    return result;
}

}  // namespace vw::sculptor
