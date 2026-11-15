module vw.world;

import std;
import vw.core;

namespace vw::physics {

auto valid_body_state(
    const body_state& state
) -> bool {
    const auto& desc = state.description;
    switch (desc.motion) {
        case body_motion::fixed:
        case body_motion::driven:
        case body_motion::loose:
        case body_motion::walker:
            break;
        default:
            return false;
    }
    if (!std::isfinite(desc.matter.mass) || desc.matter.mass <= 0.0F ||
        !std::isfinite(desc.matter.friction) || desc.matter.friction < 0.0F ||
        !std::isfinite(state.still_seconds) || state.still_seconds < 0.0F) {
        return false;
    }
    constexpr float64 low  = static_cast<float64>(std::numeric_limits<int32>::min()) + 1.0;
    constexpr float64 high = static_cast<float64>(std::numeric_limits<int32>::max()) - 1.0;
    const auto bounds      = bounds_of(desc.box);
    for (uint32 axis = 0; axis < 3; ++axis) {
        if (!std::isfinite(desc.box.center[axis]) || !std::isfinite(desc.box.half[axis]) ||
            desc.box.half[axis] <= 0.0F || !std::isfinite(state.velocity[axis]) ||
            !std::isfinite(state.spin[axis]) || !std::isfinite(bounds.min[axis]) ||
            !std::isfinite(bounds.max[axis]) || bounds.min[axis] >= bounds.max[axis] ||
            bounds.min[axis] < low || bounds.max[axis] > high) {
            return false;
        }
        for (uint32 component = 0; component < 3; ++component) {
            if (!std::isfinite(desc.box.axes[axis][component])) {
                return false;
            }
        }
        if (std::abs(math::dot(desc.box.axes[axis], desc.box.axes[axis]) - 1.0F) > 0.001F) {
            return false;
        }
        for (uint32 other = 0; other < axis; ++other) {
            if (std::abs(math::dot(desc.box.axes[axis], desc.box.axes[other])) > 0.001F) {
                return false;
            }
        }
    }
    return true;
}

auto space::capture(
    body_id body
) const -> std::optional<body_state> {
    if (!contains(body)) {
        return std::nullopt;
    }
    const auto& one = slots_[body.index];
    body_state state{
        .description =
            {
                .box           = one.box,
                .layer         = one.layer,
                .owner         = one.owner,
                .motion        = one.motion,
                .matter        = one.matter,
                .collides_with = one.collides_with,
                .still         = one.still,
            },
        .velocity      = one.velocity,
        .spin          = one.spin,
        .still_seconds = one.still_seconds,
        .asleep        = one.asleep,
        .frozen        = one.frozen,
        .supported     = one.supported,
    };
    return valid_body_state(state) ? std::optional{state} : std::nullopt;
}

auto space::restore(
    const body_state& state
) -> std::optional<body_id> {
    if (!valid_body_state(state)) {
        return std::nullopt;
    }
    const auto body   = add(state.description);
    auto& one         = slots_[body.index];
    one.velocity      = state.velocity;
    one.spin          = state.spin;
    one.still_seconds = state.still_seconds;
    one.asleep        = state.asleep;
    one.frozen        = state.frozen;
    one.supported     = state.supported;
    return body;
}
namespace {

constexpr float32 resting_skin  = 0.01f;
constexpr float32 moved_epsilon = 1.0e-3f;

auto joined(
    const spatial::aabb& a, const spatial::aabb& b
) -> spatial::aabb {
    return {
        .min = {std::min(a.min.x, b.min.x), std::min(a.min.y, b.min.y), std::min(a.min.z, b.min.z)},
        .max = {std::max(a.max.x, b.max.x), std::max(a.max.y, b.max.y), std::max(a.max.z, b.max.z)},
    };
}

auto bounds_meet(
    const spatial::aabb& a, const spatial::aabb& b
) -> bool {
    return a.min.x <= b.max.x && a.max.x >= b.min.x && a.min.y <= b.max.y && a.max.y >= b.min.y &&
        a.min.z <= b.max.z && a.max.z >= b.min.z;
}

auto moved(
    const oriented_box& box, const vec3f& by
) -> oriented_box {
    oriented_box shifted = box;
    shifted.center       = box.center + by;
    return shifted;
}

auto shrunk(
    const oriented_box& box, float32 skin
) -> oriented_box {
    oriented_box thinner = box;
    thinner.half         = {
        std::max(box.half.x - skin, 0.0f),
        std::max(box.half.y - skin, 0.0f),
        std::max(box.half.z - skin, 0.0f)
    };
    return thinner;
}

auto cell_shape(
    const vec3i& cell, float32 units
) -> oriented_box {
    const vec3f low{
        static_cast<float32>(cell.x) * units,
        static_cast<float32>(cell.y) * units,
        static_cast<float32>(cell.z) * units
    };
    return upright_box(low, low + vec3f{units, units, units});
}

auto axis_of(
    const vec3f& v, std::size_t index
) -> float32 {
    return index == 0 ? v.x : index == 1 ? v.y : v.z;
}

auto cell_axis(
    const vec3i& v, std::size_t index
) -> int32 {
    return index == 0 ? v.x : index == 1 ? v.y : v.z;
}

auto with_axis(
    vec3i v, std::size_t index, int32 value
) -> vec3i {
    (index == 0 ? v.x : index == 1 ? v.y : v.z) = value;
    return v;
}

struct cell_march final {
    vec3i cell{0, 0, 0};
    std::array<int32, 3> step{};
    std::array<float32, 3> next{};
    std::array<float32, 3> stride{};
    vec3f normal{0.0f, 0.0f, 0.0f};
    float32 entered = 0.0f;

    cell_march(
        const vec3f& from, const vec3f& path, float32 units
    ) {
        cell = {
            static_cast<int32>(std::floor(from.x / units)),
            static_cast<int32>(std::floor(from.y / units)),
            static_cast<int32>(std::floor(from.z / units))
        };
        for (std::size_t index = 0; index < 3; ++index) {
            const float32 along = axis_of(path, index);
            const float32 start = axis_of(from, index);
            if (std::abs(along) <= math::epsilon) {
                step[index]   = 0;
                next[index]   = std::numeric_limits<float32>::max();
                stride[index] = std::numeric_limits<float32>::max();
                continue;
            }
            step[index] = along > 0.0f ? 1 : -1;
            const float32 border =
                static_cast<float32>(cell_axis(cell, index) + (along > 0.0f ? 1 : 0)) * units;
            next[index]   = (border - start) / along;
            stride[index] = units / std::abs(along);
        }
    }

    auto advance() -> void {
        std::size_t axis = 0;
        if (next[1] < next[axis]) {
            axis = 1;
        }
        if (next[2] < next[axis]) {
            axis = 2;
        }
        entered = next[axis];
        cell    = with_axis(cell, axis, cell_axis(cell, axis) + step[axis]);
        next[axis] += stride[axis];
        normal                     = {0.0f, 0.0f, 0.0f};
        (axis == 0     ? normal.x :
             axis == 1 ? normal.y :
                         normal.z) = static_cast<float32>(-step[axis]);
    }

    auto leave(
        int32 side, const vec3f& from, const vec3f& path, float32 units
    ) -> void {
        const vec3i low{cell.x & -side, cell.y & -side, cell.z & -side};
        std::size_t axis = 3;
        float32 leaves   = std::numeric_limits<float32>::max();
        for (std::size_t index = 0; index < 3; ++index) {
            if (step[index] == 0) {
                continue;
            }
            const int32 border = cell_axis(low, index) + (step[index] > 0 ? side : 0);
            const float32 at   = (static_cast<float32>(border) * units - axis_of(from, index)) /
                axis_of(path, index);
            if (at < leaves) {
                leaves = at;
                axis   = index;
            }
        }
        if (axis == 3) {
            entered = leaves;
            return;
        }
        entered          = leaves;
        const vec3f here = from + path * leaves;
        for (std::size_t index = 0; index < 3; ++index) {
            const int32 first = cell_axis(low, index);
            const int32 value = index == axis ?
                (step[index] > 0 ? first + side : first - 1) :
                std::clamp(
                    static_cast<int32>(std::floor(axis_of(here, index) / units)),
                    first,
                    first + side - 1
                );
            cell              = with_axis(cell, index, value);
        }
        for (std::size_t index = 0; index < 3; ++index) {
            if (step[index] == 0) {
                continue;
            }
            const int32 border = cell_axis(cell, index) + (step[index] > 0 ? 1 : 0);
            next[index]        = (static_cast<float32>(border) * units - axis_of(from, index)) /
                axis_of(path, index);
        }
        normal                     = {0.0f, 0.0f, 0.0f};
        (axis == 0     ? normal.x :
             axis == 1 ? normal.y :
                         normal.z) = static_cast<float32>(-step[axis]);
    }
};

}  // namespace

auto broad_grid::home_of_(
    const vec3i& cell
) const -> std::size_t {
    const uint32 mixed = (static_cast<uint32>(cell.x) * 73856093U) ^
        (static_cast<uint32>(cell.y) * 19349663U) ^ (static_cast<uint32>(cell.z) * 83492791U);
    return static_cast<std::size_t>((mixed * 2654435769U) >> 7U) & (slots_.size() - 1);
}

auto broad_grid::find_(
    const vec3i& cell
) const -> std::size_t {
    if (slots_.empty()) {
        return slots_.size();
    }
    const std::size_t mask = slots_.size() - 1;
    for (std::size_t at = home_of_(cell);; at = (at + 1) & mask) {
        const cell_slot& one = slots_[at];
        if (one.capacity == 0) {
            return slots_.size();
        }
        if (one.cell == cell) {
            return at;
        }
    }
}

auto broad_grid::bodies_in(
    const vec3i& cell
) const -> std::span<const uint32> {
    const std::size_t at = find_(cell);
    if (at == slots_.size()) {
        return {};
    }
    return {bodies_.data() + slots_[at].offset, slots_[at].count};
}

auto broad_grid::grow_() -> void {
    std::vector<cell_slot> kept = std::move(slots_);
    slots_.assign(std::max<std::size_t>(kept.size() * 2, 64), cell_slot{});
    const std::size_t mask = slots_.size() - 1;
    for (const cell_slot& one : kept) {
        if (one.capacity == 0) {
            continue;
        }
        std::size_t at = home_of_(one.cell);
        while (slots_[at].capacity != 0) {
            at = (at + 1) & mask;
        }
        slots_[at] = one;
    }
}

auto broad_grid::add(
    const vec3i& cell, uint32 body
) -> void {
    constexpr uint32 first_capacity = 4;
    if ((used_ + 1) * 2 > slots_.size()) {
        grow_();
    }
    const std::size_t mask = slots_.size() - 1;
    std::size_t at         = home_of_(cell);
    while (slots_[at].capacity != 0 && slots_[at].cell != cell) {
        at = (at + 1) & mask;
    }
    if (slots_[at].capacity == 0) {
        slots_[at] = {
            .cell = cell, .offset = static_cast<uint32>(bodies_.size()), .capacity = first_capacity
        };
        bodies_.resize(bodies_.size() + first_capacity);
        ++used_;
    } else if (slots_[at].count == slots_[at].capacity) {
        cell_slot& one      = slots_[at];
        const auto moved_to = static_cast<uint32>(bodies_.size());
        bodies_.resize(bodies_.size() + static_cast<std::size_t>(one.capacity) * 2);
        std::copy_n(bodies_.begin() + one.offset, one.count, bodies_.begin() + moved_to);
        wasted_ += one.capacity;
        one.offset = moved_to;
        one.capacity *= 2;
    }
    cell_slot& one                  = slots_[at];
    bodies_[one.offset + one.count] = body;
    ++one.count;
    if (wasted_ * 2 > bodies_.size() && bodies_.size() > 4096) {
        compact_();
    }
}

auto broad_grid::remove(
    const vec3i& cell, uint32 body
) -> void {
    const std::size_t at = find_(cell);
    if (at == slots_.size()) {
        return;
    }
    cell_slot& one   = slots_[at];
    const auto first = bodies_.begin() + one.offset;
    const auto kept  = std::remove(first, first + one.count, body);
    one.count        = static_cast<uint32>(kept - first);
    if (one.count == 0) {
        wasted_ += one.capacity;
        erase_slot_(at);
    }
}

auto broad_grid::erase_slot_(
    std::size_t at
) -> void {
    const std::size_t mask = slots_.size() - 1;
    slots_[at]             = cell_slot{};
    --used_;
    for (std::size_t next = (at + 1) & mask; slots_[next].capacity != 0; next = (next + 1) & mask) {
        const std::size_t home = home_of_(slots_[next].cell);
        const bool movable = at <= next ? (home <= at || home > next) : (home <= at && home > next);
        if (movable) {
            slots_[at]   = slots_[next];
            slots_[next] = cell_slot{};
            at           = next;
        }
    }
}

auto broad_grid::compact_() -> void {
    compacted_.clear();
    for (cell_slot& one : slots_) {
        if (one.capacity == 0) {
            continue;
        }
        const auto moved_to = static_cast<uint32>(compacted_.size());
        compacted_.insert(
            compacted_.end(), bodies_.begin() + one.offset, bodies_.begin() + one.offset + one.count
        );
        compacted_.resize(compacted_.size() + (one.capacity - one.count));
        one.offset = moved_to;
    }
    bodies_.swap(compacted_);
    wasted_ = 0;
}

auto space::level_of_(
    const spatial::aabb& bounds
) -> uint8 {
    const vec3f size     = bounds.max - bounds.min;
    const float32 extent = std::max({size.x, size.y, size.z});
    for (std::size_t level = 0; level < level_cell_units.size(); ++level) {
        if (extent <= level_cell_units[level]) {
            return static_cast<uint8>(level);
        }
    }
    return static_cast<uint8>(level_cell_units.size());
}

auto space::broad_cells_of_(
    uint8 level, const spatial::aabb& bounds
) -> std::pair<vec3i, vec3i> {
    const cell_box cells = cells_under(bounds.min, bounds.max, level_cell_units[level]);
    return {cells.low, cells.high};
}

auto space::grid_of_(
    const slot& one
) -> broad_grid& {
    auto& level = levels_[one.level];
    return one.still ? level.still : level.moving;
}

auto space::count_of_(
    const slot& one
) -> uint32& {
    auto& level = levels_[one.level];
    return one.still ? level.still_bodies : level.moving_bodies;
}

auto space::enter_cells_(
    uint32 index
) -> void {
    slot& one = slots_[index];
    one.level = level_of_(one.bounds);
    if (one.level == level_cell_units.size()) {
        oversized_.push_back(index);
        return;
    }
    ++count_of_(one);
    std::tie(one.low_cell, one.high_cell) = broad_cells_of_(one.level, one.bounds);
    auto& grid                            = grid_of_(one);
    for (int32 y = one.low_cell.y; y <= one.high_cell.y; ++y) {
        for (int32 z = one.low_cell.z; z <= one.high_cell.z; ++z) {
            for (int32 x = one.low_cell.x; x <= one.high_cell.x; ++x) {
                grid.add({x, y, z}, index);
            }
        }
    }
}

auto space::leave_cells_(
    uint32 index
) -> void {
    const slot& one = slots_[index];
    if (one.level == level_cell_units.size()) {
        std::erase(oversized_, index);
        return;
    }
    --count_of_(one);
    auto& grid = grid_of_(one);
    for (int32 y = one.low_cell.y; y <= one.high_cell.y; ++y) {
        for (int32 z = one.low_cell.z; z <= one.high_cell.z; ++z) {
            for (int32 x = one.low_cell.x; x <= one.high_cell.x; ++x) {
                grid.remove({x, y, z}, index);
            }
        }
    }
}

auto space::add(
    const body_desc& desc
) -> body_id {
    uint32 index = 0;
    if (!free_slots_.empty()) {
        index = free_slots_.back();
        free_slots_.pop_back();
    } else {
        index = static_cast<uint32>(slots_.size());
        slots_.emplace_back();
    }
    slot& one         = slots_[index];
    const uint32 kept = one.generation;
    one               = {};
    one.generation    = kept;
    one.box           = desc.box;
    one.bounds        = bounds_of(desc.box);
    one.layer         = desc.layer;
    one.owner         = desc.owner;
    one.motion        = desc.motion;
    one.matter        = desc.matter;
    one.collides_with = desc.collides_with;
    one.still         = desc.still;
    one.alive         = true;
    enter_cells_(index);
    mark_moved_(index);
    ++alive_count_;
    return {.index = index, .generation = one.generation};
}

auto space::remove(
    body_id body
) -> void {
    if (!contains(body)) {
        return;
    }
    leave_cells_(body.index);
    slot& one = slots_[body.index];
    one.alive = false;
    ++one.generation;
    free_slots_.push_back(body.index);
    --alive_count_;
}

auto space::place(
    body_id body, const oriented_box& box
) -> void {
    if (!contains(body)) {
        return;
    }
    slot& one         = slots_[body.index];
    one.box           = box;
    one.bounds        = bounds_of(box);
    const uint8 level = level_of_(one.bounds);
    if (level != one.level) {
        leave_cells_(body.index);
        enter_cells_(body.index);
    } else if (level < level_cell_units.size()) {
        const auto [low, high] = broad_cells_of_(level, one.bounds);
        if (low != one.low_cell || high != one.high_cell) {
            leave_cells_(body.index);
            enter_cells_(body.index);
        }
    }
    if (drift_between(one.marked_box, box) > moved_epsilon) {
        mark_moved_(body.index);
    }
}

auto space::mark_moved_(
    uint32 index
) -> void {
    slot& one      = slots_[index];
    one.marked_box = one.box;
    if (!one.marked_moved) {
        one.marked_moved = true;
        moved_.push_back(index);
    }
}

auto space::clear_moved_() -> void {
    for (const uint32 index : moved_) {
        slots_[index].marked_moved = false;
    }
    moved_.clear();
}

auto space::set_motion(
    body_id body, body_motion motion, const body_matter& matter, layer_mask collides_with
) -> void {
    if (!contains(body)) {
        return;
    }
    slot& one = slots_[body.index];
    if (one.motion != motion) {
        one.asleep        = false;
        one.still_seconds = 0.0f;
    }
    if (one.motion != motion || one.collides_with != collides_with) {
        mark_moved_(body.index);
    }
    one.motion        = motion;
    one.matter        = matter;
    one.collides_with = collides_with;
}

auto space::set_velocity(
    body_id body, const vec3f& velocity
) -> void {
    if (contains(body)) {
        slots_[body.index].velocity = velocity;
    }
}

auto space::set_spin(
    body_id body, const vec3f& spin
) -> void {
    if (contains(body)) {
        slots_[body.index].spin = spin;
    }
}

auto space::set_frozen(
    body_id body, bool frozen
) -> void {
    if (contains(body)) {
        slots_[body.index].frozen = frozen;
    }
}

auto space::wake(
    body_id body
) -> void {
    if (contains(body) && slots_[body.index].asleep) {
        slot& one         = slots_[body.index];
        one.asleep        = false;
        one.still_seconds = 0.0f;
    }
}

auto space::set_layer(
    body_id body, layer_mask layer
) -> void {
    if (contains(body) && slots_[body.index].layer != layer) {
        slots_[body.index].layer = layer;
        mark_moved_(body.index);
    }
}

auto space::fresh_stamp_() const -> void {
    if (seen_stamp_.size() < slots_.size()) {
        seen_stamp_.resize(slots_.size(), 0);
    }
    if (++stamp_ == 0) {
        std::ranges::fill(seen_stamp_, 0);
        stamp_ = 1;
    }
}

template <typename Visit>
auto space::march_levels_(
    const vec3f& from, const vec3f& to, const query_hit* const& best, Visit&& visit
) const -> void {
    const vec3f path = to - from;
    for (std::size_t at = 0; at < levels_.size(); ++at) {
        const level& one_level = levels_[at];
        if (one_level.still_bodies + one_level.moving_bodies == 0) {
            continue;
        }
        const float32 units = level_cell_units[at];
        cell_march march{from, path, units};
        const auto most_cells = static_cast<uint32>(std::ceil(math::length(path) / units)) * 3 + 3;
        for (uint32 visited = 0; visited < most_cells && march.entered <= 1.0f; ++visited) {
            if (best != nullptr && best->share <= march.entered) {
                break;
            }
            if (one_level.still_bodies != 0) {
                for (const uint32 index : one_level.still.bodies_in(march.cell)) {
                    visit(index);
                }
            }
            if (one_level.moving_bodies != 0) {
                for (const uint32 index : one_level.moving.bodies_in(march.cell)) {
                    visit(index);
                }
            }
            march.advance();
        }
    }
    for (const uint32 index : oversized_) {
        visit(index);
    }
}

auto space::gather_(
    const spatial::aabb& bounds, layer_mask layers
) const -> void {
    gathered_.clear();
    fresh_stamp_();
    const auto take = [&](uint32 index) {
        if (seen_stamp_[index] == stamp_) {
            return;
        }
        seen_stamp_[index] = stamp_;
        const slot& one    = slots_[index];
        if ((one.layer & layers) != 0 && bounds_meet(one.bounds, bounds)) {
            gathered_.push_back(index);
        }
    };
    const auto scan = [&](const broad_grid& grid, const vec3i& low, const vec3i& high) {
        for (int32 y = low.y; y <= high.y; ++y) {
            for (int32 z = low.z; z <= high.z; ++z) {
                for (int32 x = low.x; x <= high.x; ++x) {
                    for (const uint32 index : grid.bodies_in({x, y, z})) {
                        take(index);
                    }
                }
            }
        }
    };
    for (std::size_t at = 0; at < levels_.size(); ++at) {
        const level& one_level = levels_[at];
        if (one_level.still_bodies + one_level.moving_bodies == 0) {
            continue;
        }
        const auto [low, high] = broad_cells_of_(static_cast<uint8>(at), bounds);
        if (one_level.still_bodies != 0) {
            scan(one_level.still, low, high);
        }
        if (one_level.moving_bodies != 0) {
            scan(one_level.moving, low, high);
        }
    }
    for (const uint32 index : oversized_) {
        take(index);
    }
}

auto space::overlap(
    const voxel_field* voxels,
    const oriented_box& box,
    layer_mask layers,
    std::vector<body_id>& bodies_out
) const -> bool {
    bodies_out.clear();
    gather_(bounds_of(box), layers);
    for (const uint32 index : gathered_) {
        if (boxes_overlap(box, slots_[index].box)) {
            bodies_out.push_back({.index = index, .generation = slots_[index].generation});
        }
    }
    if (voxels == nullptr) {
        return false;
    }
    skipped_cells_.clear();
    const spatial::aabb bounds = bounds_of(box);
    if (!block_.load(*voxels, cells_under(bounds.min, bounds.max, voxels->cell_units()))) {
        return true;
    }
    return touches_voxels_(*voxels, box, cell_overlap{box, voxels->cell_units()}).has_value();
}

auto space::touches_voxels_(
    const voxel_field& voxels, const oriented_box& box, const cell_overlap& meeting
) const -> std::optional<vec3i> {
    const float32 units        = voxels.cell_units();
    const spatial::aabb bounds = bounds_of(box);
    const cell_box cells       = cells_under(bounds.min, bounds.max, units);
    if (!block_.is_loaded()) {
        return cells.low;
    }
    for (int32 y = cells.low.y; y <= cells.high.y; ++y) {
        for (int32 z = cells.low.z; z <= cells.high.z; ++z) {
            for (int32 x = cells.low.x; x <= cells.high.x; ++x) {
                const vec3i cell{x, y, z};
                if (!block_.region().contains(cell)) {
                    return cell;
                }
                if (block_.is_solid(cell) && meeting.meets(box.center, cell) &&
                    !std::ranges::contains(skipped_cells_, cell)) {
                    return cell;
                }
            }
        }
    }
    return std::nullopt;
}

auto space::collect_voxels_(
    const voxel_field& voxels, const oriented_box& box, std::vector<vec3i>& out
) const -> void {
    const float32 units        = voxels.cell_units();
    const spatial::aabb bounds = bounds_of(box);
    const cell_box cells       = cells_under(bounds.min, bounds.max, units);
    const cell_overlap meeting{box, units};
    for (int32 y = cells.low.y; y <= cells.high.y; ++y) {
        for (int32 z = cells.low.z; z <= cells.high.z; ++z) {
            for (int32 x = cells.low.x; x <= cells.high.x; ++x) {
                const vec3i cell{x, y, z};
                if (block_.is_solid(cell) && meeting.meets(box.center, cell)) {
                    out.push_back(cell);
                }
            }
        }
    }
}

auto space::touches_bodies_(
    const oriented_box& box, layer_mask layers
) const -> std::optional<body_id> {
    for (const uint32 index : gathered_) {
        if ((slots_[index].layer & layers) != 0 && boxes_overlap(box, slots_[index].box)) {
            return body_id{.index = index, .generation = slots_[index].generation};
        }
    }
    return std::nullopt;
}

auto space::ray_through_voxels_(
    const voxel_field& voxels, const vec3f& from, const vec3f& to
) const -> std::optional<query_hit> {
    const float32 units  = voxels.cell_units();
    const vec3f path     = to - from;
    const float32 length = math::length(path);
    cell_march march{from, path, units};
    const auto most_cells = static_cast<uint32>(std::ceil(length / units)) * 3 + 3;
    for (uint32 visited = 0; visited < most_cells && march.entered <= 1.0f; ++visited) {
        const cell_cube here = voxels.cube_at(march.cell);
        if (here.kind == cell_kind::unloaded) {
            return std::nullopt;
        }
        if (here.kind == cell_kind::open && here.side > 1) {
            march.leave(here.side, from, path, units);
            continue;
        }
        if (here.kind == cell_kind::solid) {
            const vec3f normal =
                visited == 0 && length > math::epsilon ? path * (-1.0f / length) : march.normal;
            return query_hit{
                .share  = march.entered,
                .point  = from + path * march.entered,
                .normal = normal,
                .cell   = march.cell,
            };
        }
        march.advance();
    }
    return std::nullopt;
}

auto space::ray_through_bodies_(
    const vec3f& from, const vec3f& to, layer_mask layers, const body_filter* counts
) const -> std::optional<query_hit> {
    if (layers == 0) {
        return std::nullopt;
    }
    const vec3f path = to - from;
    fresh_stamp_();
    std::optional<query_hit> best;
    const query_hit* nearest = nullptr;
    const auto test          = [&](uint32 index) {
        if (seen_stamp_[index] == stamp_) {
            return;
        }
        seen_stamp_[index] = stamp_;
        const slot& one    = slots_[index];
        if ((one.layer & layers) == 0 ||
            (counts != nullptr && !(*counts)({.index = index, .generation = one.generation}))) {
            return;
        }
        const auto crossed = box_crossed(one.box, from, to);
        if (crossed && (!best || crossed->share < best->share)) {
            best = query_hit{
                         .share  = crossed->share,
                         .point  = from + path * crossed->share,
                         .normal = crossed->normal,
                         .body   = {.index = index, .generation = one.generation},
            };
            nearest = &*best;
        }
    };
    march_levels_(from, to, nearest, test);
    return best;
}

auto space::bodies_along(
    const vec3f& from, const vec3f& to, layer_mask layers, std::vector<body_id>& out
) const -> void {
    out.clear();
    if (layers == 0) {
        return;
    }
    fresh_stamp_();
    const query_hit* none = nullptr;
    march_levels_(from, to, none, [&](uint32 index) {
        if (seen_stamp_[index] == stamp_) {
            return;
        }
        seen_stamp_[index] = stamp_;
        const slot& one    = slots_[index];
        if ((one.layer & layers) != 0 && box_crossed(one.box, from, to)) {
            out.push_back({.index = index, .generation = one.generation});
        }
    });
}

auto space::cast_ray(
    const voxel_field* voxels, const vec3f& from, const vec3f& to, layer_mask layers
) const -> std::optional<query_hit> {
    return cast_ray_(voxels, from, to, layers, nullptr);
}

auto space::cast_ray(
    const voxel_field* voxels,
    const vec3f& from,
    const vec3f& to,
    layer_mask layers,
    const body_filter& counts
) const -> std::optional<query_hit> {
    return cast_ray_(voxels, from, to, layers, &counts);
}

auto space::cast_ray_(
    const voxel_field* voxels,
    const vec3f& from,
    const vec3f& to,
    layer_mask layers,
    const body_filter* counts
) const -> std::optional<query_hit> {
    auto hit = ray_through_bodies_(from, to, layers, counts);
    if (voxels != nullptr) {
        const auto ground = ray_through_voxels_(*voxels, from, to);
        if (ground && (!hit || ground->share < hit->share)) {
            hit = ground;
        }
    }
    return hit;
}

auto space::sweep(
    const voxel_field* voxels,
    const oriented_box& box,
    const vec3f& motion,
    layer_mask layers,
    body_id ignored
) const -> std::optional<query_hit> {
    return sweep_(voxels, box, motion, layers, ignored, nullptr);
}

auto space::sweep(
    const voxel_field* voxels,
    const oriented_box& box,
    const vec3f& motion,
    layer_mask layers,
    const body_filter& counts
) const -> std::optional<query_hit> {
    return sweep_(voxels, box, motion, layers, {}, &counts);
}

auto space::sweep_(
    const voxel_field* voxels,
    const oriented_box& box,
    const vec3f& motion,
    layer_mask layers,
    body_id ignored,
    const body_filter* counts
) const -> std::optional<query_hit> {
    const oriented_box moving = shrunk(box, resting_skin);
    const spatial::aabb swept = joined(bounds_of(moving), bounds_of(moved(moving, motion)));
    gather_(swept, layers);
    if (ignored.is_valid()) {
        std::erase(gathered_, ignored.index);
    }
    if (counts != nullptr) {
        std::erase_if(gathered_, [&](uint32 index) {
            return !(*counts)({.index = index, .generation = slots_[index].generation});
        });
    }
    std::erase_if(gathered_, [&](uint32 index) {
        return boxes_overlap(moving, slots_[index].box);
    });
    const bool sees_voxels = voxels != nullptr;
    const cell_overlap meeting{moving, sees_voxels ? voxels->cell_units() : 1.0f};
    skipped_cells_.clear();
    if (sees_voxels) {
        static_cast<void>(
            block_.load(*voxels, cells_under(swept.min, swept.max, voxels->cell_units()))
        );
        collect_voxels_(*voxels, moving, skipped_cells_);
    }

    const auto struck =
        [&](float32 share) -> std::optional<std::pair<std::optional<body_id>, vec3i>> {
        const oriented_box at = moved(moving, motion * share);
        if (const auto body = touches_bodies_(at, layers)) {
            return std::pair{std::optional{*body}, vec3i{0, 0, 0}};
        }
        if (sees_voxels) {
            if (const auto cell = touches_voxels_(*voxels, at, meeting)) {
                return std::pair{std::optional<body_id>{}, *cell};
            }
        }
        return std::nullopt;
    };

    const float32 thinnest =
        std::max(2.0f * std::min({moving.half.x, moving.half.y, moving.half.z}), 0.5f);
    const auto steps = std::clamp(
        static_cast<uint32>(std::ceil(math::length(motion) / thinnest)), 1U, most_sweep_steps
    );

    float32 free_share = 0.0f;
    auto touched       = struck(0.0f);
    float32 hit_share  = 0.0f;
    for (uint32 step = 1; step <= steps && !touched; ++step) {
        const float32 share = static_cast<float32>(step) / static_cast<float32>(steps);
        touched             = struck(share);
        if (touched) {
            hit_share = share;
        } else {
            free_share = share;
        }
    }
    if (!touched) {
        return std::nullopt;
    }
    for (uint32 round = 0; round < sweep_refinements && hit_share > 0.0f; ++round) {
        const float32 middle = (free_share + hit_share) * 0.5f;
        if (const auto closer = struck(middle)) {
            touched   = closer;
            hit_share = middle;
        } else {
            free_share = middle;
        }
    }

    skipped_cells_.clear();
    const oriented_box at    = moved(box, motion * hit_share);
    const auto& [body, cell] = *touched;
    const oriented_box other =
        body ? slots_[body->index].box : cell_shape(cell, voxels->cell_units());
    const auto parting = box_parted(at, other);
    return query_hit{
        .share  = free_share,
        .point  = closest_point(other, at.center),
        .normal = parting ? parting->normal : vec3f{0.0f, 1.0f, 0.0f},
        .body   = body.value_or(body_id{}),
        .cell   = cell,
    };
}

auto space::touching(
    const voxel_field* voxels,
    body_id body,
    layer_mask layers,
    std::vector<body_contact>& out,
    float32 margin
) const -> bool {
    out.clear();
    if (!contains(body)) {
        return true;
    }
    touching_bodies_(body, layers, out, margin, margin, {});
    return touching_voxels_(voxels, body, out, margin);
}

auto space::touching_bodies_(
    body_id body,
    layer_mask layers,
    std::vector<body_contact>& out,
    float32 margin,
    float32 reach,
    std::span<const float32> awake_reach
) const -> void {
    const oriented_box box = grown(slots_[body.index].box, margin);
    gather_(bounds_of(box), layers);
    for (const uint32 index : gathered_) {
        const slot& other          = slots_[index];
        const bool reaches_further = index < awake_reach.size() &&
            (awake_reach[index] > reach || (awake_reach[index] == reach && index < body.index));
        if (index == body.index) {
            continue;
        }
        if (reaches_further && other.motion == body_motion::loose && !other.asleep &&
            !other.frozen) {
            out.push_back(
                {.other    = {.index = index, .generation = other.generation},
                 .manifold = {.count = 0}}
            );
            continue;
        }
        if (auto made = box_contact(box, other.box)) {
            const float32 back_onto = made->key < 3 ? 0.0f : made->key < 6 ? margin : margin * 0.5f;
            for (uint32 point = 0; point < made->count; ++point) {
                made->points[point].depth -= margin;
                made->points[point].position =
                    made->points[point].position + made->normal * back_onto;
            }
            out.push_back(
                {.other = {.index = index, .generation = other.generation}, .manifold = *made}
            );
        }
    }
}

auto space::touching_voxels_(
    const voxel_field* voxels, body_id body, std::vector<body_contact>& out, float32 margin
) const -> bool {
    if (voxels == nullptr) {
        return true;
    }
    const oriented_box box = grown(slots_[body.index].box, margin);
    const float32 units    = voxels->cell_units();
    if (!block_.load(*voxels, voxel_contact_finder::region_for(box, units))) {
        return false;
    }
    found_manifolds_.clear();
    finder_.find(box, block_, units, found_manifolds_, margin);
    for (contact_manifold& made : found_manifolds_) {
        for (uint32 point = 0; point < made.count; ++point) {
            made.points[point].depth -= margin;
            made.points[point].position = made.points[point].position + made.normal * margin;
        }
        out.push_back({.manifold = made});
    }
    return true;
}

}  // namespace vw::physics
