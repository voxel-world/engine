module vw.testbed.creative;

import std;
import vw.core;
import vw.world;

namespace vw::testbed {
namespace {

constexpr int32 preset_count = static_cast<int32>(voxel_menu.size());

auto chunk_of(
    vec3i cell
) -> vec3i {
    constexpr auto shift = std::countr_zero(static_cast<uint32>(ecs::chunk::size));
    return {cell.x >> shift, cell.y >> shift, cell.z >> shift};
}

}  // namespace

auto creative_selection::slot_count_() const -> int32 {
    return preset_count + (custom_.is_empty() ? 0 : 1);
}

auto creative_selection::selected() const -> std::optional<voxel> {
    if (slot_ == 0) {
        return std::nullopt;
    }
    return slot_ > preset_count ? custom_ : voxel_menu[static_cast<std::size_t>(slot_ - 1)].id;
}

auto creative_selection::select(
    int32 slot
) -> void {
    if (slot >= 0 && slot <= slot_count_()) {
        slot_            = slot;
        wheel_remainder_ = 0.0;
    }
}

auto creative_selection::sample(
    voxel id
) -> void {
    if (id.is_empty()) {
        return;
    }
    const auto found = std::ranges::find(voxel_menu, id, &voxel_choice::id);
    if (found == voxel_menu.end()) {
        custom_ = id;
    }
    select(static_cast<int32>(found - voxel_menu.begin()) + 1);
}

auto creative_selection::scroll(
    float64 offset
) -> void {
    if (!std::isfinite(offset)) {
        return;
    }
    float64 steps    = 0.0;
    wheel_remainder_ = std::modf(wheel_remainder_ + offset, &steps);
    if (steps == 0.0) {
        return;
    }
    const int32 count = slot_count_();
    const int32 from  = slot_ == 0 ? (steps > 0.0 ? count : 1) : slot_;
    const auto delta  = static_cast<int32>(std::fmod(steps, static_cast<float64>(count)));
    slot_             = 1 + ((from - 1 + delta + count) % count);
}

auto creative_selection::set_brush_size(
    int32 side
) -> void {
    if (std::ranges::contains(brush_sizes, side)) {
        brush_size_ = side;
    }
}

auto pick_voxel(
    const ecs::world_grid& grid, vec3f eye, vec3f direction, int32 reach_voxels
) -> std::optional<voxel_pick> {
    const float32 length = math::length(direction);
    if (reach_voxels <= 0 || !std::isfinite(length) || length <= 0.0F) {
        return std::nullopt;
    }
    const vec3f dir            = direction / length;
    const vec3f origin         = eye / static_cast<float32>(grid.world_units_per_voxel());
    const auto reach           = static_cast<float32>(std::min(reach_voxels, 128));
    constexpr float32 far_away = std::numeric_limits<float32>::infinity();

    vec3i at{};
    vec3i step{};
    vec3f next{far_away};
    vec3f span{far_away};
    for (std::size_t axis = 0; axis < 3; ++axis) {
        if (!std::isfinite(origin[axis]) ||
            std::abs(origin[axis]) + reach >=
                static_cast<float32>(std::numeric_limits<int32>::max())) {
            return std::nullopt;
        }
        at[axis] = static_cast<int32>(std::floor(origin[axis]));
        if (dir[axis] == 0.0F) {
            continue;
        }
        step[axis]      = dir[axis] > 0.0F ? 1 : -1;
        span[axis]      = std::abs(1.0F / dir[axis]);
        const auto edge = static_cast<float32>(at[axis]) + (dir[axis] > 0.0F ? 1.0F : 0.0F);
        next[axis]      = (edge - origin[axis]) / dir[axis];
    }

    ecs::world_read_context world{grid};
    vec3i empty = at;
    for (;;) {
        if (!world.chunk_known(chunk_of(at))) {
            return std::nullopt;
        }
        if (!world.matter_at(at).is_empty()) {
            if (at == empty) {
                return std::nullopt;
            }
            return voxel_pick{at, empty};
        }
        std::size_t axis = next.x < next.y ? 0 : 1;
        if (next.z < next[axis]) {
            axis = 2;
        }
        if (next[axis] > reach) {
            return std::nullopt;
        }
        empty = at;
        at[axis] += step[axis];
        next[axis] += span[axis];
    }
}

auto brush_bounds_for(
    voxel_pick hit, edit_action action, int32 side
) -> std::optional<brush_bounds> {
    if ((action != edit_action::place && action != edit_action::remove) ||
        !std::ranges::contains(brush_sizes, side) ||
        !content::inside_world(chunk_of(hit.solid_voxel_pos))) {
        return std::nullopt;
    }
    const auto face = std::ranges::find_if(spatial::cube::face_offsets, [&](vec3i offset) {
        return hit.solid_voxel_pos + offset == hit.empty_voxel_pos;
    });
    if (face == spatial::cube::face_offsets.end()) {
        return std::nullopt;
    }
    const vec3i normal = *face;
    const int32 radius = side / 2;
    const vec3i center = action == edit_action::place ?
        hit.empty_voxel_pos + normal * radius :
        hit.solid_voxel_pos - normal * radius;
    return brush_bounds{center - vec3i{radius}, center + vec3i{radius}};
}

auto apply_brush(
    ecs::world_grid& grid,
    voxel_pick hit,
    edit_action action,
    const creative_selection& selection,
    vec3i camera_cell
) -> std::expected<ecs::world_edit_result, ecs::world_edit_error> {
    const auto selected = selection.selected();
    const auto bounds   = brush_bounds_for(hit, action, selection.brush_size());
    if (!selected || !bounds) {
        return std::unexpected(ecs::world_edit_error::invalid_region);
    }
    const bool placing = action == edit_action::place;
    if (placing && bounds->contains(camera_cell)) {
        return std::unexpected(ecs::world_edit_error::occupied);
    }
    if (!content::inside_world(chunk_of(bounds->low)) ||
        !content::inside_world(chunk_of(bounds->high))) {
        return std::unexpected(ecs::world_edit_error::outside_world);
    }

    auto edit = grid.begin_edit();
    if (!edit) {
        return std::unexpected(edit.error());
    }
    const auto target = edit->read_matter(hit.solid_voxel_pos);
    if (!target) {
        return std::unexpected(target.error());
    }
    if (target->is_empty()) {
        return std::unexpected(ecs::world_edit_error::stale);
    }
    const auto filled =
        edit->fill_voxels(bounds->low, bounds->high, placing ? *selected : voxel{}, placing);
    if (!filled) {
        return std::unexpected(filled.error());
    }
    return edit->commit();
}

auto place_sleeping_bridge(
    ecs::world& world, vec3i center, bool along_x
) -> std::expected<ecs::world_edit_result, ecs::world_edit_error> {
    auto* grid = world.system<ecs::world_grid_system>().grid();
    if (!grid) {
        return std::unexpected(ecs::world_edit_error::closed);
    }
    const vec3i radius = along_x ? vec3i{7, 0, 1} : vec3i{1, 0, 7};
    const brush_bounds span{center - radius, center + radius};
    auto edit = grid->begin_edit();
    if (!edit) {
        return std::unexpected(edit.error());
    }
    for (int32 z = span.low.z; z <= span.high.z; ++z) {
        for (int32 x = span.low.x; x <= span.high.x; ++x) {
            const auto below = edit->read_matter({x, center.y - 1, z});
            if (!below) {
                return std::unexpected(below.error());
            }
            if (!below->is_empty()) {
                return std::unexpected(ecs::world_edit_error::occupied);
            }
        }
    }
    const auto placed = edit->fill_voxels(span.low, span.high, falling_voxel, true);
    if (!placed) {
        return std::unexpected(placed.error());
    }
    if (*placed != span.cell_count()) {
        return std::unexpected(ecs::world_edit_error::occupied);
    }
    auto& enabled       = world.system<ecs::cell_simulation_system>().settings().enabled;
    const bool previous = std::exchange(enabled, false);
    const auto result   = edit->commit();
    enabled             = previous;
    return result;
}

}  // namespace vw::testbed
