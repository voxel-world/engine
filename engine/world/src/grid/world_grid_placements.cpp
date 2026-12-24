module vw.world;

import std;
import vw.core;
import vw.world.content;
import :ecs;
import :physics;

namespace vw::ecs {

namespace {

constexpr float32 fixture_edge   = 0.01F;
constexpr uint32 missing_fixture = std::numeric_limits<uint32>::max();

auto covers(
    const physics::cell_box& outer, const physics::cell_box& inner
) -> bool {
    return outer.low.x <= inner.low.x && outer.low.y <= inner.low.y && outer.low.z <= inner.low.z &&
        outer.high.x >= inner.high.x && outer.high.y >= inner.high.y &&
        outer.high.z >= inner.high.z;
}

auto overlaps(
    const physics::cell_box& a, const physics::cell_box& b
) -> bool {
    return a.low.x <= b.high.x && b.low.x <= a.high.x && a.low.y <= b.high.y &&
        b.low.y <= a.high.y && a.low.z <= b.high.z && b.low.z <= a.high.z;
}

auto unique_owners(
    std::vector<entity>& owners
) -> void {
    std::ranges::sort(owners, [](entity a, entity b) { return a < b; });
    owners.erase(std::unique(owners.begin(), owners.end()), owners.end());
}

}  // namespace

auto world_grid::clear_fixtures_() -> void {
    while (!fixtures_.empty()) {
        unseat_fixture(fixtures_.back().owner);
    }
}

auto world_grid::seat_fixture(
    entity owner
) -> bool {
    return seat_fixture_(owner, std::nullopt, true).has_value();
}

auto world_grid::seat_fixture(
    entity owner, const physics::cell_box& cells
) -> std::expected<void, placement_error> {
    return seat_fixture_(owner, cells, false);
}

auto world_grid::fixture_host_(
    entity owner
) const -> world_grid* {
    return world_->system<world_grid_system>().fixture_host_(owner);
}

auto world_grid::prepare_fixture_(
    entity owner, std::optional<physics::cell_box> footprint, const transform& pose
) const -> std::expected<fixture_entry, placement_error> {
    const auto& reg = world_->registry();
    if (!reg.alive(owner) || reg.try_get<fixture_component>(owner) == nullptr ||
        reg.try_get<transform_component>(owner) == nullptr) {
        return std::unexpected(placement_error::invalid_owner);
    }
    if (const auto* host = fixture_host_(owner); host != nullptr && host != this) {
        return std::unexpected(placement_error::placement_conflict);
    }
    const auto* collider = reg.try_get<collider_component>(owner);
    if (collider == nullptr) {
        return std::unexpected(placement_error::missing_collider);
    }
    fixture_entry entry{.owner = owner};
    const quat turn   = pose.get_rotation();
    const vec3f scale = pose.get_scale();
    if (!std::isfinite(scale.x) || !std::isfinite(scale.y) || !std::isfinite(scale.z) ||
        scale.x <= 0.0F || scale.y <= 0.0F || scale.z <= 0.0F) {
        return std::unexpected(placement_error::invalid_footprint);
    }
    const float32 turn_length =
        turn.x * turn.x + turn.y * turn.y + turn.z * turn.z + turn.w * turn.w;
    if (!std::isfinite(turn_length) || std::abs(turn_length - 1.0F) > 0.001F) {
        return std::unexpected(placement_error::invalid_footprint);
    }
    const mat4f turned = math::rotation_matrix(turn);
    for (const collider_box& box : collider->boxes) {
        if ((box.layers & spatial_layer::solid) == 0) {
            continue;
        }
        const quat local_turn           = box.rotation;
        const float32 local_turn_length = local_turn.x * local_turn.x +
            local_turn.y * local_turn.y + local_turn.z * local_turn.z + local_turn.w * local_turn.w;
        if (!std::isfinite(local_turn_length) || std::abs(local_turn_length - 1.0F) > 0.001F) {
            return std::unexpected(placement_error::invalid_footprint);
        }
        const physics::oriented_box made{
            .center = pose.get_position() +
                (turned *
                 vec3f{
                     box.position.x * scale.x, box.position.y * scale.y, box.position.z * scale.z
                 }),
            .axes = physics::axes_of(turn * box.rotation),
            .half = vec3f{box.size.x * scale.x, box.size.y * scale.y, box.size.z * scale.z} * 0.5F,
        };
        if (!std::isfinite(made.half.x) || !std::isfinite(made.half.y) ||
            !std::isfinite(made.half.z) || made.half.x <= 0.0F || made.half.y <= 0.0F ||
            made.half.z <= 0.0F) {
            return std::unexpected(placement_error::invalid_footprint);
        }
        const auto bounds = physics::bounds_of(made);
        const auto finite = [](vec3f value) {
            return std::isfinite(value.x) && std::isfinite(value.y) && std::isfinite(value.z);
        };
        if (!finite(made.center) || !finite(bounds.min) || !finite(bounds.max) ||
            !std::ranges::all_of(made.axes, finite)) {
            return std::unexpected(placement_error::invalid_footprint);
        }
        entry.low  = entry.boxes.empty() ? bounds.min : math::min(entry.low, bounds.min);
        entry.high = entry.boxes.empty() ? bounds.max : math::max(entry.high, bounds.max);
        entry.boxes.push_back(made);
    }
    if (entry.boxes.empty()) {
        return std::unexpected(placement_error::missing_collider);
    }
    const float64 unit    = static_cast<float64>(world_units_per_voxel_);
    const auto valid_cell = [&](float32 at) {
        const float64 cell = std::floor(static_cast<float64>(at) / unit);
        return std::isfinite(cell) &&
            cell > static_cast<float64>(std::numeric_limits<int32>::min()) + 1.0 &&
            cell < static_cast<float64>(std::numeric_limits<int32>::max()) - 1.0;
    };
    if (!valid_cell(entry.low.x) || !valid_cell(entry.low.y) || !valid_cell(entry.low.z) ||
        !valid_cell(entry.high.x) || !valid_cell(entry.high.y) || !valid_cell(entry.high.z)) {
        return std::unexpected(placement_error::invalid_footprint);
    }
    const auto below = [&](float32 at) {
        return static_cast<int32>(std::floor(static_cast<float64>(at) / unit));
    };
    const physics::cell_box bounds{
        .low =
            {below(entry.low.x + fixture_edge),
             below(entry.low.y + fixture_edge),
             below(entry.low.z + fixture_edge)},
        .high = {
            below(entry.high.x - fixture_edge),
            below(entry.high.y - fixture_edge),
            below(entry.high.z - fixture_edge)
        },
    };
    entry.cells = footprint.value_or(bounds);
    if (entry.cells.low.x > entry.cells.high.x || entry.cells.low.y > entry.cells.high.y ||
        entry.cells.low.z > entry.cells.high.z || !covers(entry.cells, bounds)) {
        return std::unexpected(placement_error::invalid_footprint);
    }
    entry.under_low     = {bounds.low.x, below(entry.low.y - fixture_edge), bounds.low.z};
    entry.under_high    = {bounds.high.x, entry.under_low.y, bounds.high.z};
    const auto* layered = reg.try_get<spatial_component>(owner);
    entry.layer         = static_cast<physics::layer_mask>(
        layered != nullptr ? layered->layer : spatial_layer::fixture
    );
    return entry;
}

auto world_grid::publish_fixture_(
    fixture_entry&& entry
) -> void {
    const entity owner = entry.owner;
    auto* fixture      = world_->registry().try_get<fixture_component>(owner);
    if (fixture == nullptr) {
        std::terminate();
    }
    const auto below = [&](float32 at) {
        return static_cast<int32>(std::floor(static_cast<float64>(at) / world_units_per_voxel_));
    };
    if (!placements_.reserve(entry.cells, owner)) {
        std::terminate();
    }
    for (int32 y = entry.cells.low.y >> 6; y <= (entry.cells.high.y >> 6); ++y) {
        for (int32 z = entry.cells.low.z >> 6; z <= (entry.cells.high.z >> 6); ++z) {
            for (int32 x = entry.cells.low.x >> 6; x <= (entry.cells.high.x >> 6); ++x) {
                fixture_chunks_.try_emplace({x, y, z}).first->push_back(owner);
            }
        }
    }
    auto& physics = world_->system<physics_system>();
    entry.bodies.reserve(entry.boxes.size());
    for (const auto& box : entry.boxes) {
        entry.bodies.push_back(physics.add_fixed_box(owner, box, entry.layer));
    }
    if (owner.index >= fixture_slots_.size()) {
        fixture_slots_.resize(static_cast<std::size_t>(owner.index) + 1, missing_fixture);
    }
    fixture_slots_[owner.index] = static_cast<uint32>(fixtures_.size());
    fixtures_.push_back(std::move(entry));
    const auto& seated = fixtures_.back();
    fixture->chunk_    = {
        below((seated.low.x + seated.high.x) * 0.5F) >> 6,
        seated.under_low.y >> 6,
        below((seated.low.z + seated.high.z) * 0.5F) >> 6,
    };
    fixture->seated_             = true;
    fixture->seating_suppressed_ = false;
    world_->system<world_grid_system>().bind_fixture_host_(owner, *this);
    note_fixture_chunks_(seated, fixture->chunk_);
}

auto world_grid::seat_fixture_(
    entity owner, std::optional<physics::cell_box> footprint, bool replace_cover
) -> std::expected<void, placement_error> {
    const auto* fixture = world_->registry().try_get<fixture_component>(owner);
    const auto* placed  = world_->registry().try_get<transform_component>(owner);
    if (fixture == nullptr || placed == nullptr || fixture->broken_) {
        return std::unexpected(placement_error::invalid_owner);
    }
    if (const auto* host = fixture_host_(owner); host != nullptr && host != this) {
        return std::unexpected(placement_error::placement_conflict);
    }
    if (auto* existing = fixture_(owner)) {
        if (!footprint ||
            (existing->cells.low == footprint->low && existing->cells.high == footprint->high)) {
            return {};
        }
        return std::unexpected(placement_error::placement_conflict);
    }
    auto prepared = prepare_fixture_(owner, footprint, *placed);
    if (!prepared) {
        return std::unexpected(prepared.error());
    }
    auto& entry = *prepared;
    for (int32 y = entry.cells.low.y >> 6; y <= (entry.cells.high.y >> 6); ++y) {
        for (int32 z = entry.cells.low.z >> 6; z <= (entry.cells.high.z >> 6); ++z) {
            for (int32 x = entry.cells.low.x >> 6; x <= (entry.cells.high.x >> 6); ++x) {
                if (!chunk_known({x, y, z})) {
                    return std::unexpected(placement_error::unknown_column);
                }
            }
        }
    }
    const world_read_context terrain_reads{*this};
    const world_read_context support_reads{*this};
    for (int64 y = entry.cells.low.y; y <= entry.cells.high.y; ++y) {
        for (int64 z = entry.cells.low.z; z <= entry.cells.high.z; ++z) {
            for (int64 x = entry.cells.low.x; x <= entry.cells.high.x; ++x) {
                const vec3i at{static_cast<int32>(x), static_cast<int32>(y), static_cast<int32>(z)};
                const auto* terrain = terrain_reads.find_chunk({at.x >> 6, at.y >> 6, at.z >> 6});
                if (terrain != nullptr &&
                    !terrain->get_color({at.x & 63, at.y & 63, at.z & 63}).is_empty()) {
                    return std::unexpected(placement_error::terrain_conflict);
                }
                if (placements_.at(at).is_valid()) {
                    return std::unexpected(placement_error::placement_conflict);
                }
                if (!replace_cover && cover_at(at) != 0) {
                    return std::unexpected(placement_error::cover_conflict);
                }
            }
        }
    }
    bool supported = false;
    for (int32 z = entry.under_low.z; z <= entry.under_high.z && !supported; ++z) {
        for (int32 x = entry.under_low.x; x <= entry.under_high.x; ++x) {
            const auto* ground = support_reads.find_chunk({x >> 6, entry.under_low.y >> 6, z >> 6});
            if (ground != nullptr &&
                !ground->get_color({x & 63, entry.under_low.y & 63, z & 63}).is_empty()) {
                supported = true;
                break;
            }
        }
    }
    if (!supported && !replace_cover) {
        return std::unexpected(placement_error::no_support);
    }
    if (replace_cover) {
        for (int64 y = entry.cells.low.y; y <= entry.cells.high.y; ++y) {
            for (int64 z = entry.cells.low.z; z <= entry.cells.high.z; ++z) {
                for (int64 x = entry.cells.low.x; x <= entry.cells.high.x; ++x) {
                    clear_cover_at_(
                        {static_cast<int32>(x), static_cast<int32>(y), static_cast<int32>(z)}
                    );
                }
            }
        }
    }
    publish_fixture_(std::move(entry));
    if (!supported) {
        break_fixture_(owner);
    }
    return {};
}

auto world_grid::fixture_(
    entity owner
) -> fixture_entry* {
    if (owner.index >= fixture_slots_.size()) {
        return nullptr;
    }
    const uint32 slot = fixture_slots_[owner.index];
    return slot < fixtures_.size() && fixtures_[slot].owner == owner ? &fixtures_[slot] : nullptr;
}

auto world_grid::fixture_(
    entity owner
) const -> const fixture_entry* {
    if (owner.index >= fixture_slots_.size()) {
        return nullptr;
    }
    const uint32 slot = fixture_slots_[owner.index];
    return slot < fixtures_.size() && fixtures_[slot].owner == owner ? &fixtures_[slot] : nullptr;
}

auto world_grid::release_fixture_bodies_(
    fixture_entry& entry
) -> void {
    auto& physics = world_->system<physics_system>();
    for (const auto body : entry.bodies) {
        physics.remove_fixed_box(body);
    }
    entry.bodies.clear();
}

auto world_grid::take_fixture_(
    entity owner
) -> std::optional<fixture_entry> {
    auto* held = fixture_(owner);
    if (held == nullptr) {
        return std::nullopt;
    }
    const uint32 slot     = fixture_slots_[owner.index];
    fixture_entry removed = std::move(*held);
    if (slot + 1 != fixtures_.size()) {
        fixtures_[slot]                             = std::move(fixtures_.back());
        fixture_slots_[fixtures_[slot].owner.index] = slot;
    }
    fixtures_.pop_back();
    fixture_slots_[owner.index] = missing_fixture;
    placements_.erase(removed.cells, owner);
    for (int32 y = removed.cells.low.y >> 6; y <= (removed.cells.high.y >> 6); ++y) {
        for (int32 z = removed.cells.low.z >> 6; z <= (removed.cells.high.z >> 6); ++z) {
            for (int32 x = removed.cells.low.x >> 6; x <= (removed.cells.high.x >> 6); ++x) {
                if (auto* references = fixture_chunks_.find({x, y, z})) {
                    std::erase(*references, owner);
                    if (references->empty()) {
                        fixture_chunks_.erase({x, y, z});
                    }
                }
            }
        }
    }
    release_fixture_bodies_(removed);
    return removed;
}

auto world_grid::unseat_fixture(
    entity owner
) -> void {
    auto* fixture = world_->registry().try_get<fixture_component>(owner);
    if (const auto* host = world_->system<world_grid_system>().fixture_host_(owner);
        host != nullptr && host != this) {
        return;
    }
    auto removed = take_fixture_(owner);
    if (!removed) {
        return;
    }
    world_->system<world_grid_system>().unbind_fixture_host_(owner, *this);
    const vec3i anchor = fixture != nullptr ? fixture->chunk_ : vec3i{};
    if (fixture != nullptr) {
        fixture->seated_ = false;
    }
    if (removed) {
        note_fixture_chunks_(*removed, anchor);
    }
}

auto world_grid::take_broken_fixtures() -> std::vector<entity> {
    return std::exchange(broken_fixtures_, {});
}

auto world_grid::clear_cover_at_(
    vec3i cell
) -> void {
    static_cast<void>(placements_.set_cover(cell, 0));
}

auto world_grid::break_fixture_(
    entity owner
) -> void {
    auto removed = take_fixture_(owner);
    if (!removed) {
        return;
    }
    auto* fixture = world_->registry().try_get<fixture_component>(owner);
    world_->system<world_grid_system>().unbind_fixture_host_(owner, *this);
    const vec3i anchor = fixture != nullptr ? fixture->chunk_ : vec3i{};
    if (fixture != nullptr) {
        fixture->seated_ = false;
        fixture->broken_ = true;
    }
    broken_fixtures_.push_back(owner);
    note_fixture_chunks_(*removed, anchor);
}

auto world_grid::note_fixture_chunks_(
    const fixture_entry& entry, vec3i
) -> void {
    for (int32 y = entry.cells.low.y >> 6; y <= (entry.cells.high.y >> 6); ++y) {
        for (int32 z = entry.cells.low.z >> 6; z <= (entry.cells.high.z >> 6); ++z) {
            for (int32 x = entry.cells.low.x >> 6; x <= (entry.cells.high.x >> 6); ++x) {
                if (has_column({x, z})) {
                    note_occupancy_change_({.chunk = {x, y, z}});
                }
            }
        }
    }
}

auto world_grid::check_support_near_(
    std::span<const vec3i> chunks
) -> void {
    fixture_query_scratch_.clear();
    for (const vec3i coord : chunks) {
        placements_.owners_in(coord, fixture_query_scratch_);
        placements_.owners_in(coord + vec3i{0, 1, 0}, fixture_query_scratch_);
    }
    unique_owners(fixture_query_scratch_);
    for (const entity owner : fixture_query_scratch_) {
        const auto* candidate = fixture_(owner);
        if (candidate == nullptr) {
            continue;
        }
        const auto& entry = *candidate;
        const bool near   = std::ranges::any_of(chunks, [&](vec3i coord) {
            return coord.y == (entry.under_low.y >> 6) && coord.x >= (entry.under_low.x >> 6) &&
                coord.x <= (entry.under_high.x >> 6) && coord.z >= (entry.under_low.z >> 6) &&
                coord.z <= (entry.under_high.z >> 6);
        });
        if (!near) {
            continue;
        }
        bool supported = false;
        bool unknown   = false;
        for (int32 z = entry.under_low.z; z <= entry.under_high.z && !supported; ++z) {
            for (int32 x = entry.under_low.x; x <= entry.under_high.x; ++x) {
                if (!chunk_known({x >> 6, entry.under_low.y >> 6, z >> 6})) {
                    unknown = true;
                    continue;
                }
                const auto* ground = find_chunk({x >> 6, entry.under_low.y >> 6, z >> 6});
                if (ground != nullptr &&
                    !ground->get_color({x & 63, entry.under_low.y & 63, z & 63}).is_empty()) {
                    supported = true;
                    break;
                }
            }
        }
        if (!supported && !unknown) {
            break_fixture_(entry.owner);
        }
    }
}

auto world_grid::unload_fixture_chunk_(
    vec3i coord
) -> void {
    const auto* references = fixture_chunks_.find(coord);
    if (references == nullptr) {
        return;
    }
    fixture_query_scratch_.assign(references->begin(), references->end());
    for (const entity owner : fixture_query_scratch_) {
        const auto* candidate = fixture_(owner);
        if (candidate == nullptr) {
            continue;
        }
        const auto& entry = *candidate;
        bool retained     = false;
        for (int32 y = entry.cells.low.y >> 6; y <= (entry.cells.high.y >> 6) && !retained; ++y) {
            for (int32 z = entry.cells.low.z >> 6; z <= (entry.cells.high.z >> 6) && !retained;
                 ++z) {
                for (int32 x = entry.cells.low.x >> 6; x <= (entry.cells.high.x >> 6); ++x) {
                    if (has_chunk({x, y, z})) {
                        retained = true;
                        break;
                    }
                }
            }
        }
        if (!retained) {
            unseat_fixture(entry.owner);
        }
    }
}

auto world_grid::collect_carved_fixtures_(
    vec3i low, vec3i high, std::vector<entity>& owners
) const -> void {
    const physics::cell_box region{.low = low, .high = high};
    fixture_query_scratch_.clear();
    for (int32 y = low.y >> 6; y <= (high.y >> 6); ++y) {
        for (int32 z = low.z >> 6; z <= (high.z >> 6); ++z) {
            for (int32 x = low.x >> 6; x <= (high.x >> 6); ++x) {
                placements_.owners_in({x, y, z}, fixture_query_scratch_);
            }
        }
    }
    unique_owners(fixture_query_scratch_);
    for (const entity owner : fixture_query_scratch_) {
        const auto* entry = fixture_(owner);
        if (entry != nullptr && overlaps(entry->cells, region)) {
            owners.push_back(owner);
        }
    }
}

auto world_grid::reconcile_fixture_chunk_(
    vec3i coord
) -> void {
    if (!fixture_chunks_.contains(coord)) {
        return;
    }
    const auto* terrain = find_chunk(coord);
    if (terrain == nullptr) {
        return;
    }
    const vec3i low  = coord * chunk::size;
    const vec3i high = low + vec3i{63, 63, 63};
    fixture_query_scratch_.clear();
    placements_.owners_in(coord, fixture_query_scratch_);
    unique_owners(fixture_query_scratch_);
    for (const entity owner : fixture_query_scratch_) {
        const auto* candidate = fixture_(owner);
        if (candidate == nullptr) {
            continue;
        }
        const auto& entry = *candidate;
        const vec3i from{
            std::max(entry.cells.low.x, low.x),
            std::max(entry.cells.low.y, low.y),
            std::max(entry.cells.low.z, low.z)
        };
        const vec3i to{
            std::min(entry.cells.high.x, high.x),
            std::min(entry.cells.high.y, high.y),
            std::min(entry.cells.high.z, high.z)
        };
        std::optional<vec3i> conflict;
        for (int64 y = from.y; y <= to.y && !conflict; ++y) {
            for (int64 z = from.z; z <= to.z && !conflict; ++z) {
                for (int64 x = from.x; x <= to.x; ++x) {
                    if (!terrain
                             ->get_color(
                                 {static_cast<int32>(x & 63),
                                  static_cast<int32>(y & 63),
                                  static_cast<int32>(z & 63)}
                             )
                             .is_empty()) {
                        conflict = vec3i{
                            static_cast<int32>(x), static_cast<int32>(y), static_cast<int32>(z)
                        };
                        break;
                    }
                }
            }
        }
        if (conflict) {
            placement_conflicts_.push_back({.owner = entry.owner, .cell = *conflict});
            break_fixture_(entry.owner);
        }
    }
}

auto world_grid::reconcile_fixture_support_(
    vec3i coord
) -> void {
    placement_cover_scratch_.clear();
    fixture_query_scratch_.clear();
    placements_.owners_in(coord + vec3i{0, 1, 0}, fixture_query_scratch_);
    placements_.owners_in(coord, fixture_query_scratch_);
    unique_owners(fixture_query_scratch_);
    for (const entity owner : fixture_query_scratch_) {
        const auto* candidate = fixture_(owner);
        if (candidate == nullptr) {
            continue;
        }
        const auto& entry = *candidate;
        if (coord.y == (entry.under_low.y >> 6) && coord.x >= (entry.under_low.x >> 6) &&
            coord.x <= (entry.under_high.x >> 6) && coord.z >= (entry.under_low.z >> 6) &&
            coord.z <= (entry.under_high.z >> 6)) {
            placement_cover_scratch_.push_back(coord);
            break;
        }
    }
    if (!placement_cover_scratch_.empty()) {
        const std::vector<vec3i> changed = placement_cover_scratch_;
        check_support_near_(changed);
    }
}

auto world_grid::reconcile_fixture_column_(
    vec2i coord
) -> void {
    const std::vector<int32> levels{column_levels(coord).begin(), column_levels(coord).end()};
    for (const int32 y : levels) {
        reconcile_fixture_chunk_({coord.x, y, coord.y});
    }
    placement_cover_scratch_.clear();
    for (const auto& entry : fixtures_) {
        const int32 support_y = entry.under_low.y >> 6;
        if (coord.x >= (entry.under_low.x >> 6) && coord.x <= (entry.under_high.x >> 6) &&
            coord.y >= (entry.under_low.z >> 6) && coord.y <= (entry.under_high.z >> 6)) {
            const vec3i changed{coord.x, support_y, coord.y};
            if (!std::ranges::contains(placement_cover_scratch_, changed)) {
                placement_cover_scratch_.push_back(changed);
            }
        }
    }
    if (!placement_cover_scratch_.empty()) {
        const std::vector<vec3i> changed = placement_cover_scratch_;
        check_support_near_(changed);
    }
}

}  // namespace vw::ecs
