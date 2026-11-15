module vw.world.content;

import std;
import vw.core;

namespace vw::content {
namespace {

auto make_edit_result(
    model_registry& registry, vec3i size, int32 units
) -> std::shared_ptr<model> {
    return std::make_shared<model>(
        registry.get_identity_pool(), registry.get_page_pool(), size.x, size.y, size.z, units
    );
}

}  // namespace

auto voxel_batch::apply_to(
    model& target
) const -> void {
    model_writer writer{target};
    writer.apply(*this);
}

auto occupied_bounds(
    const model& source
) -> std::optional<voxel_bounds> {
    return occupied_bounds(source.read_view());
}

auto occupied_bounds(
    content_read_view source
) -> std::optional<voxel_bounds> {
    if (!source.valid()) {
        return std::nullopt;
    }
    const auto size = source.size();
    voxel_bounds bounds{.min = size, .max = vec3i{-1, -1, -1}};
    const auto include = [&](vec3i min, vec3i max) {
        for (std::size_t axis = 0; axis < 3; ++axis) {
            bounds.min[axis] = std::min(bounds.min[axis], min[axis]);
            bounds.max[axis] = std::max(bounds.max[axis], max[axis]);
        }
    };
    for (int32 pz = 0; pz < source.pages_z(); ++pz) {
        for (int32 py = 0; py < source.pages_y(); ++py) {
            for (int32 px = 0; px < source.pages_x(); ++px) {
                const auto mode = source.get_page_mode(px, py, pz);
                if (mode == page_mode::empty) {
                    continue;
                }
                const vec3i base{px * voxel_page_size, py * voxel_page_size, pz * voxel_page_size};
                const vec3i limit{
                    std::min(base.x + voxel_page_size, size.x),
                    std::min(base.y + voxel_page_size, size.y),
                    std::min(base.z + voxel_page_size, size.z),
                };
                if (mode == page_mode::uniform) {
                    if (!source.get_page_fill(px, py, pz).is_empty()) {
                        include(base, {limit.x - 1, limit.y - 1, limit.z - 1});
                    }
                    continue;
                }
                const auto page      = source.get_page(px, py, pz);
                const uint32 valid_x = (uint32{1} << (limit.x - base.x)) - 1;
                for (int32 z = 0; z < limit.z - base.z; ++z) {
                    for (int32 y = 0; y < limit.y - base.y; ++y) {
                        const auto row = page.row_bits(y, z) & valid_x;
                        if (row == 0) {
                            continue;
                        }
                        const int32 min_x = static_cast<int32>(std::countr_zero(row));
                        const int32 max_x = 31 - static_cast<int32>(std::countl_zero(row));
                        include(
                            {base.x + min_x, base.y + y, base.z + z},
                            {base.x + max_x, base.y + y, base.z + z}
                        );
                    }
                }
            }
        }
    }

    if (bounds.max.x < bounds.min.x) {
        return std::nullopt;
    }

    return bounds;
}

auto trimmed(
    const model& source, model_registry& registry
) -> std::shared_ptr<model> {
    const auto bounds = occupied_bounds(source);
    if (!bounds) {
        return nullptr;
    }

    const auto new_size = bounds->size();
    if (new_size == source.size()) {
        return nullptr;
    }

    auto result = make_edit_result(registry, new_size, source.world_units_per_voxel());

    {
        model_writer writer{*result};

        for (int32 x = 0; x < new_size.x; ++x) {
            for (int32 y = 0; y < new_size.y; ++y) {
                for (int32 z = 0; z < new_size.z; ++z) {
                    const auto from =
                        vec3i{x + bounds->min.x, y + bounds->min.y, z + bounds->min.z};
                    writer.set(x, y, z, source.get_matter(from));
                    writer.set_state({x, y, z}, source.get_state(from));
                }
            }
        }
    }

    result->set_pivot(
        source.pivot() -
        vec3f{
            static_cast<float32>(bounds->min.x),
            static_cast<float32>(bounds->min.y),
            static_cast<float32>(bounds->min.z),
        }
    );

    return result;
}

namespace {

constexpr int32 quarter_turns_in_full = 4;

constexpr auto index_of(
    voxel_axis axis
) -> std::size_t {
    return std::to_underlying(axis);
}

constexpr auto next_axis(
    voxel_axis axis
) -> voxel_axis {
    return static_cast<voxel_axis>((std::to_underlying(axis) + 1) % 3);
}

auto composed(
    const voxel_orientation& first, const voxel_orientation& then
) -> voxel_orientation {
    voxel_orientation result;

    for (std::size_t i = 0; i < 3; ++i) {
        const auto via        = index_of(then.source_axis[i]);
        result.source_axis[i] = first.source_axis[via];
        result.flipped[i]     = then.flipped[i] != first.flipped[via];
    }

    return result;
}

auto quarter_turn(
    voxel_axis axis
) -> voxel_orientation {
    const auto from = next_axis(axis);
    const auto to   = next_axis(from);

    voxel_orientation result;
    result.source_axis[index_of(to)]   = from;
    result.source_axis[index_of(from)] = to;
    result.flipped[index_of(from)]     = true;

    return result;
}

auto source_position(
    vec3i at, vec3i source_size, const voxel_orientation& how
) -> vec3i {
    vec3i from;
    for (std::size_t i = 0; i < 3; ++i) {
        const auto axis = index_of(how.source_axis[i]);
        from[axis]      = how.flipped[i] ? source_size[axis] - 1 - at[i] : at[i];
    }
    return from;
}

auto to_float(
    vec3i value
) -> vec3f {
    return vec3f{
        static_cast<float32>(value.x),
        static_cast<float32>(value.y),
        static_cast<float32>(value.z),
    };
}

auto contains(
    const voxel_bounds& box, vec3i pos
) -> bool {
    return pos.x >= box.min.x && pos.x <= box.max.x && pos.y >= box.min.y && pos.y <= box.max.y &&
        pos.z >= box.min.z && pos.z <= box.max.z;
}

}  // namespace

auto mirrored_orientation(
    voxel_axis axis
) -> voxel_orientation {
    voxel_orientation result;
    result.flipped[index_of(axis)] = true;
    return result;
}

auto rotated_orientation(
    voxel_axis axis, int32 quarter_turns
) -> voxel_orientation {
    const auto turns =
        ((quarter_turns % quarter_turns_in_full) + quarter_turns_in_full) % quarter_turns_in_full;
    const auto step = quarter_turn(axis);

    voxel_orientation result;
    for (int32 i = 0; i < turns; ++i) {
        result = composed(result, step);
    }

    return result;
}

auto reoriented(
    const model& source, const voxel_orientation& how, model_registry& registry
) -> std::shared_ptr<model> {
    const auto source_size  = source.size();
    const auto source_pivot = source.pivot();

    vec3i new_size;
    vec3f new_pivot;
    for (std::size_t i = 0; i < 3; ++i) {
        const auto from = index_of(how.source_axis[i]);
        new_size[i]     = source_size[from];
        new_pivot[i]    = how.flipped[i] ?
               static_cast<float32>(source_size[from]) - source_pivot[from] :
               source_pivot[from];
    }

    auto result = make_edit_result(registry, new_size, source.world_units_per_voxel());

    {
        model_writer writer{*result};

        vec3i at;
        for (at.x = 0; at.x < new_size.x; ++at.x) {
            for (at.y = 0; at.y < new_size.y; ++at.y) {
                for (at.z = 0; at.z < new_size.z; ++at.z) {
                    const auto from = source_position(at, source_size, how);
                    writer.set(at, source.get_matter(from));
                    writer.set_state(at, source.get_state(from));
                }
            }
        }
    }

    result->set_pivot(new_pivot);

    return result;
}

auto clamped(
    const voxel_bounds& region, vec3i size
) -> std::optional<voxel_bounds> {
    voxel_bounds result;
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
    const model& source, const voxel_bounds& region
) -> voxel_clip {
    const auto inside = clamped(region, source.size());
    if (!inside) {
        return voxel_clip{};
    }

    voxel_clip clip;
    clip.size                  = inside->size();
    clip.corner_from_pivot     = to_float(inside->min) - source.pivot();
    clip.world_units_per_voxel = source.world_units_per_voxel();
    clip.voxels.resize(static_cast<std::size_t>(clip.size.x * clip.size.y * clip.size.z));
    clip.states.resize(clip.voxels.size());

    vec3i at;
    for (at.x = 0; at.x < clip.size.x; ++at.x) {
        for (at.y = 0; at.y < clip.size.y; ++at.y) {
            for (at.z = 0; at.z < clip.size.z; ++at.z) {
                clip.voxels[clip.index_of(at)] = source.get_matter(
                    at.x + inside->min.x, at.y + inside->min.y, at.z + inside->min.z
                );
                clip.states[clip.index_of(at)] = source.get_state(
                    {at.x + inside->min.x, at.y + inside->min.y, at.z + inside->min.z}
                );
            }
        }
    }

    return clip;
}

auto erased(
    const model& source, const voxel_bounds& region, model_registry& registry
) -> std::shared_ptr<model> {
    const auto size = source.size();
    auto result     = make_edit_result(registry, size, source.world_units_per_voxel());

    {
        model_writer writer{*result};

        vec3i at;
        for (at.x = 0; at.x < size.x; ++at.x) {
            for (at.y = 0; at.y < size.y; ++at.y) {
                for (at.z = 0; at.z < size.z; ++at.z) {
                    if (contains(region, at)) {
                        continue;
                    }

                    writer.set(at, source.get_matter(at));
                    writer.set_state(at, source.get_state(at));
                }
            }
        }
    }

    result->set_pivot(source.pivot());

    return result;
}

auto filled(
    const model& source,
    const voxel_bounds& region,
    matter value,
    fill_scope scope,
    model_registry& registry
) -> std::shared_ptr<model> {
    const auto size = source.size();
    auto result     = make_edit_result(registry, size, source.world_units_per_voxel());

    {
        model_writer writer{*result};

        vec3i at;
        for (at.x = 0; at.x < size.x; ++at.x) {
            for (at.y = 0; at.y < size.y; ++at.y) {
                for (at.z = 0; at.z < size.z; ++at.z) {
                    auto cell = source.get_matter(at);

                    const bool takes = contains(region, at) &&
                        (scope == fill_scope::every_cell || !cell.is_empty());
                    if (takes) {
                        cell = scope == fill_scope::solid_only ?
                            matter{value.color, cell.made_of} :
                            value;
                    }

                    writer.set(at, cell);
                    writer.set_state(
                        at, cell == source.get_matter(at) ? source.get_state(at) : voxel_state{}
                    );
                }
            }
        }
    }

    result->set_pivot(source.pivot());

    return result;
}

auto occupied_bounds(
    const voxel_clip& clip
) -> std::optional<voxel_bounds> {
    voxel_bounds bounds{.min = clip.size, .max = vec3i{-1, -1, -1}};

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
    const model& target, const voxel_clip& clip
) -> vec3i {
    const auto corner = target.pivot() + clip.corner_from_pivot;
    return vec3i{
        static_cast<int32>(std::lround(corner.x)),
        static_cast<int32>(std::lround(corner.y)),
        static_cast<int32>(std::lround(corner.z)),
    };
}

auto pasted(
    const model& target,
    const voxel_clip& clip,
    vec3i origin,
    paste_mode mode,
    model_registry& registry
) -> std::shared_ptr<model> {
    const auto target_size = target.size();
    const auto target_box  = voxel_bounds{
         .min = vec3i{0, 0, 0},
         .max = vec3i{target_size.x - 1, target_size.y - 1, target_size.z - 1},
    };
    const auto clip_box = voxel_bounds{
        .min = origin,
        .max = vec3i{
            origin.x + clip.size.x - 1, origin.y + clip.size.y - 1, origin.z + clip.size.z - 1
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

    const auto new_size = grown.size();
    auto result         = make_edit_result(registry, new_size, target.world_units_per_voxel());

    {
        model_writer writer{*result};

        vec3i at;
        for (at.x = 0; at.x < new_size.x; ++at.x) {
            for (at.y = 0; at.y < new_size.y; ++at.y) {
                for (at.z = 0; at.z < new_size.z; ++at.z) {
                    const auto in_target =
                        vec3i{at.x + grown.min.x, at.y + grown.min.y, at.z + grown.min.z};

                    matter value;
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
                        value = target.get_matter(in_target);
                        state = target.get_state(in_target);
                    } else if (!taken) {
                        value = {};
                        state = {};
                    }

                    writer.set(at, value);
                    writer.set_state(at, state);
                }
            }
        }
    }

    result->set_pivot(target.pivot() - to_float(grown.min));

    return result;
}

auto reoriented(
    const voxel_clip& source, const voxel_orientation& how
) -> voxel_clip {
    voxel_clip result;
    for (std::size_t i = 0; i < 3; ++i) {
        result.size[i] = source.size[index_of(how.source_axis[i])];
    }

    const auto shrink        = to_float(source.size) - to_float(result.size);
    result.corner_from_pivot = source.corner_from_pivot + shrink * 0.5F;
    result.voxels.resize(source.voxels.size());
    result.states.resize(source.voxels.size());
    result.world_units_per_voxel = source.world_units_per_voxel;

    vec3i at;
    for (at.x = 0; at.x < result.size.x; ++at.x) {
        for (at.y = 0; at.y < result.size.y; ++at.y) {
            for (at.z = 0; at.z < result.size.z; ++at.z) {
                result.voxels[result.index_of(at)] =
                    source.at(source_position(at, source.size, how));
                result.states[result.index_of(at)] =
                    source.state_at(source_position(at, source.size, how));
            }
        }
    }

    return result;
}

auto contains(
    vec3i size, vec3i position
) -> bool {
    return position.x >= 0 && position.x < size.x && position.y >= 0 && position.y < size.y &&
        position.z >= 0 && position.z < size.z;
}

auto edited(
    const model& source, std::span<const voxel_edit> edits, model_registry& registry
) -> std::shared_ptr<model> {
    const auto size = source.size();
    auto result     = make_edit_result(registry, size, source.world_units_per_voxel());

    {
        model_writer writer{*result};

        vec3i at;
        for (at.x = 0; at.x < size.x; ++at.x) {
            for (at.y = 0; at.y < size.y; ++at.y) {
                for (at.z = 0; at.z < size.z; ++at.z) {
                    const auto cell = source.get_matter(at);
                    writer.set(at, cell);
                    writer.set_state(at, source.get_state(at));
                }
            }
        }

        for (const voxel_edit& edit : edits) {
            if (contains(size, edit.position)) {
                writer.set(edit.position, edit.value);
            }
        }
    }

    result->set_pivot(source.pivot());

    return result;
}

auto resized(
    const model& source, vec3i grown_at_min, vec3i grown_at_max, model_registry& registry
) -> std::shared_ptr<model> {
    const auto old_size = source.size();
    const vec3i size{
        old_size.x + grown_at_min.x + grown_at_max.x,
        old_size.y + grown_at_min.y + grown_at_max.y,
        old_size.z + grown_at_min.z + grown_at_max.z,
    };
    if (size.x < 1 || size.y < 1 || size.z < 1) {
        return nullptr;
    }

    auto result = make_edit_result(registry, size, source.world_units_per_voxel());

    {
        model_writer writer{*result};

        vec3i at;
        for (at.x = 0; at.x < size.x; ++at.x) {
            for (at.y = 0; at.y < size.y; ++at.y) {
                for (at.z = 0; at.z < size.z; ++at.z) {
                    const vec3i from{
                        at.x - grown_at_min.x, at.y - grown_at_min.y, at.z - grown_at_min.z
                    };
                    if (!contains(old_size, from)) {
                        continue;
                    }

                    writer.set(at, source.get_matter(from));
                    writer.set_state(at, source.get_state(from));
                }
            }
        }
    }

    result->set_pivot(source.pivot() + to_float(grown_at_min));

    return result;
}

}  // namespace vw::content
