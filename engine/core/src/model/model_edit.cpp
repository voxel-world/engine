module vw.core;

import std;
import :model.edit;

namespace vw::content {

auto occupied_bounds(
    model_view source
) -> std::optional<voxel_bounds> {
    if (!source.valid())
        return {};
    const auto size = source.size();
    voxel_bounds bounds{.min = size, .max = vec3i{-1, -1, -1}};
    const auto include = [&](vec3i min, vec3i max) {
        for (std::size_t axis = 0; axis < 3; ++axis) {
            bounds.min[axis] = std::min(bounds.min[axis], min[axis]);
            bounds.max[axis] = std::max(bounds.max[axis], max[axis]);
        }
    };
    for (int32 pz = 0; pz < (size.z + voxel_page_size - 1) / voxel_page_size; ++pz) {
        for (int32 py = 0; py < (size.y + voxel_page_size - 1) / voxel_page_size; ++py) {
            for (int32 px = 0; px < (size.x + voxel_page_size - 1) / voxel_page_size; ++px) {
                const auto page = source.page_at({px, py, pz});
                const vec3i base{px * voxel_page_size, py * voxel_page_size, pz * voxel_page_size};
                const auto limit = base + page.extent;
                if (page.colors.is_uniform()) {
                    if (!page.colors.uniform.is_empty()) {
                        include(base, {limit.x - 1, limit.y - 1, limit.z - 1});
                    }
                    continue;
                }
                std::array<color_id, voxel_page_volume> scratch;
                const auto cells = page.colors.cells(scratch);
                for (int32 z = 0; z < limit.z - base.z; ++z) {
                    for (int32 y = 0; y < limit.y - base.y; ++y) {
                        const auto row =
                            detail::color_row_bits(cells.data() + voxel_page_local_index(0, y, z)) &
                            ((1U << page.extent.x) - 1);
                        if (!row)
                            continue;
                        const int32 first = std::countr_zero(row);
                        const int32 last  = 31 - std::countl_zero(row);
                        include(
                            {base.x + first, base.y + y, base.z + z},
                            {base.x + last, base.y + y, base.z + z}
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
    model_view source
) -> std::optional<model_draft> {
    const auto bounds = occupied_bounds(source);
    if (!bounds) {
        return {};
    }

    const auto new_size = bounds->size();
    if (new_size == source.size()) {
        return {};
    }

    auto result = model_draft::create(new_size, source.world_units_per_voxel());
    if (!result)
        return {};

    for (int32 x = 0; x < new_size.x; ++x) {
        for (int32 y = 0; y < new_size.y; ++y) {
            for (int32 z = 0; z < new_size.z; ++z) {
                const auto from = vec3i{x + bounds->min.x, y + bounds->min.y, z + bounds->min.z};
                static_cast<void>(result->set_voxel({x, y, z}, source.voxel_at(from)));
                static_cast<void>(result->set_state({x, y, z}, source.state_at(from)));
            }
        }
    }

    if (const auto moved = result->set_pivot(
            source.pivot() -
            vec3f{
                static_cast<float32>(bounds->min.x),
                static_cast<float32>(bounds->min.y),
                static_cast<float32>(bounds->min.z),
            }
        );
        !moved)
        return {};

    return std::move(*result);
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

auto to_float(
    vec3i value
) -> vec3f {
    return vec3f{
        static_cast<float32>(value.x),
        static_cast<float32>(value.y),
        static_cast<float32>(value.z),
    };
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
    model_view source, const voxel_orientation& how
) -> std::expected<model_draft, model_error> {
    if (!source.valid())
        return std::unexpected(model_error::invalid_handle);
    const auto source_size  = source.size();
    const auto source_pivot = source.pivot();

    std::array<bool, 3> used{};
    for (const auto axis : how.source_axis) {
        const auto i = index_of(axis);
        if (i >= used.size() || used[i])
            return std::unexpected(model_error::invalid_position);
        used[i] = true;
    }
    vec3i new_size;
    vec3f new_pivot;
    for (std::size_t i = 0; i < 3; ++i) {
        const auto from = index_of(how.source_axis[i]);
        new_size[i]     = source_size[from];
        new_pivot[i]    = how.flipped[i] ?
               static_cast<float32>(source_size[from]) - source_pivot[from] :
               source_pivot[from];
    }

    auto result = model_draft::create(new_size, source.world_units_per_voxel());
    if (!result)
        return std::unexpected(result.error());

    vec3i at;
    for (at.x = 0; at.x < new_size.x; ++at.x) {
        for (at.y = 0; at.y < new_size.y; ++at.y) {
            for (at.z = 0; at.z < new_size.z; ++at.z) {
                const auto from = how.source_at(at, source_size);
                static_cast<void>(result->set_voxel(at, source.voxel_at(from)));
                static_cast<void>(result->set_state(at, source.state_at(from)));
            }
        }
    }

    if (const auto moved = result->set_pivot(new_pivot); !moved)
        return std::unexpected(moved.error());

    return result;
}

auto contains(
    vec3i size, vec3i position
) -> bool {
    return position.x >= 0 && position.x < size.x && position.y >= 0 && position.y < size.y &&
        position.z >= 0 && position.z < size.z;
}

auto edited(
    model_view source, std::span<const voxel_edit> edits
) -> std::expected<model_draft, model_error> {
    auto result = copy_draft(source);
    if (!result)
        return std::unexpected(result.error());
    for (const auto& edit : edits) {
        if (contains(source.size(), edit.position))
            static_cast<void>(result->set_voxel(edit.position, edit.value));
    }
    return result;
}

auto resized(
    model_view source, vec3i grown_at_min, vec3i grown_at_max
) -> std::expected<model_draft, model_error> {
    if (!source.valid())
        return std::unexpected(model_error::invalid_handle);
    const auto old_size = source.size();
    vec3i size;
    for (std::size_t axis = 0; axis < 3; ++axis) {
        const auto extent =
            static_cast<int64>(old_size[axis]) + grown_at_min[axis] + grown_at_max[axis];
        if (extent < 1 || extent > 64 || grown_at_min[axis] < -old_size[axis] ||
            grown_at_max[axis] < -old_size[axis])
            return std::unexpected(model_error::invalid_extents);
        size[axis] = static_cast<int32>(extent);
    }

    auto result = model_draft::create(size, source.world_units_per_voxel());
    if (!result)
        return std::unexpected(result.error());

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

                static_cast<void>(result->set_voxel(at, source.voxel_at(from)));
                static_cast<void>(result->set_state(at, source.state_at(from)));
            }
        }
    }

    if (const auto moved = result->set_pivot(source.pivot() + to_float(grown_at_min)); !moved)
        return std::unexpected(moved.error());

    return result;
}

}  // namespace vw::content
