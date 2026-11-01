module vw.world;

import std;
import vw.core;
import vw.asset;
import vw.physics;

namespace vw::ecs {

namespace {

constexpr float32 fixture_edge = 0.01f;

auto fresh_occupancy_serial() -> uint64 {
    static std::atomic<uint64> grids_made{1};
    return grids_made.fetch_add(1) << 32;
}

auto overlaps(const vec3f& low_a, const vec3f& high_a, const vec3f& low_b, const vec3f& high_b) -> bool {
    return low_a.x < high_b.x && low_b.x < high_a.x && low_a.y < high_b.y && low_b.y < high_a.y &&
        low_a.z < high_b.z && low_b.z < high_a.z;
}

}  // namespace

world_grid::world_grid(
    world& w, int32 world_units_per_voxel
)
    : world_(&w)
    , world_units_per_voxel_(world_units_per_voxel)
    , occupancy_first_serial_(fresh_occupancy_serial()) {}

auto world_grid::get_voxel(
    vec3i world_pos
) const -> voxel {
    auto cc = world_to_chunk_coord(world_pos);
    const chunk* it = find_chunk(cc);
    if (it == nullptr) {
        return voxels::air;
    }
    auto lc = world_to_local_coord(world_pos);
    return it->get_voxel(lc / world_units_per_voxel_);
}

auto world_grid::get_matter(
    vec3i world_pos
) const -> matter {
    const chunk* it = find_chunk(world_to_chunk_coord(world_pos));
    if (it == nullptr) {
        return matter{};
    }
    return it->get_matter(world_to_local_coord(world_pos) / world_units_per_voxel_);
}

auto world_grid::set_voxel(
    vec3i world_pos, matter v
) -> void {
    auto cc = world_to_chunk_coord(world_pos);
    chunk* it = get_chunk(cc);
    if (it == nullptr) {
        return;
    }
    const auto lc = world_to_local_coord(world_pos) / world_units_per_voxel_;
    it->set_voxel(lc, v);

    const vec3i at = (cc * chunk::size) + lc;
    set_cover_(v.is_empty() ? at : at - vec3i{0, 1, 0}, 0);

    note_occupancy_change_({.chunk = cc, .voxel = at, .whole_chunk = false});
    redraw_chunk_(cc);

    for (const spatial::cube::face face : spatial::cube::faces) {
        if (lc[spatial::cube::axis_index(spatial::cube::normal_axis(face))] == spatial::cube::boundary_coordinate(face, chunk::size)) {
            renew_seam_(cc + spatial::cube::normal_offset(face), spatial::cube::opposite(face));
        }
    }
    check_support_near_(std::span{&cc, 1});
}

// см. docs/architecture/world.md#мировая-сетка
auto world_grid::renew_seam_(
    vec3i chunk_coord, spatial::cube::face face
) -> void {
    chunk* it = get_chunk(chunk_coord);
    chunk* source = get_chunk(chunk_coord + spatial::cube::normal_offset(face));
    if (it == nullptr || source == nullptr) {
        return;
    }
    it->get_volume()->set_boundary_slice(face, source->get_volume()->voxels());
    if (const auto& shape = it->get_model()) {
        shape->mark_changed();
    }
    redraw_chunk_(chunk_coord);
}

// см. docs/architecture/world.md#мировая-сетка
auto world_grid::redraw_chunk_(
    vec3i chunk_coord
) -> void {
    chunk* it = get_chunk(chunk_coord);
    if (it == nullptr) {
        return;
    }
    chunk& held = *it;
    if (held.ensure_entity()) {
        ++drawn_chunks_;
    }
    if (held.get_entity().is_valid()) {
        world_->registry().request_change<model_component>(held.get_entity());
    }
}

// см. docs/architecture/world.md#мировая-сетка
auto world_grid::fill_voxels(
    vec3i low, vec3i high, matter v, bool only_empty
) -> uint32 {
    constexpr int32 side = chunk::size;
    const auto chunk_of  = [](int32 at) { return at >= 0 ? at / side : (at - side + 1) / side; };

    uint32 written = 0;
    std::vector<vec3i> touched;
    for (int32 cy = chunk_of(low.y); cy <= chunk_of(high.y); ++cy) {
        for (int32 cz = chunk_of(low.z); cz <= chunk_of(high.z); ++cz) {
            for (int32 cx = chunk_of(low.x); cx <= chunk_of(high.x); ++cx) {
                const vec3i cc{cx, cy, cz};
                chunk* it = get_chunk(cc);
                if (it == nullptr) {
                    continue;
                }
                const vec3i base = cc * side;
                const vec3i from{
                    std::max(low.x - base.x, 0), std::max(low.y - base.y, 0), std::max(low.z - base.z, 0)
                };
                const vec3i to{
                    std::min(high.x - base.x, side - 1), std::min(high.y - base.y, side - 1),
                    std::min(high.z - base.z, side - 1)
                };

                it->fill_box(from, to, v, only_empty, filled_);
                if (!filled_.empty()) {
                    const int32 under = v.is_empty() ? 0 : 1;
                    it->get_volume()->cover().clear_box(
                        {from.x, std::max(from.y - under, 0), from.z}, to
                    );
                    if (under == 1 && from.y == 0) {
                        if (chunk* below = get_chunk(cc - vec3i{0, 1, 0}); below != nullptr) {
                            below->get_volume()->cover().clear_box(
                                {from.x, side - 1, from.z}, {to.x, side - 1, to.z}
                            );
                        }
                    }
                }
                if (const auto here = static_cast<uint32>(filled_.size()); here > 0) {
                    written += here;
                    touched.push_back(cc);
                    note_occupancy_change_({.chunk = cc});
                }
            }
        }
    }

    for (const vec3i cc : touched) {
        redraw_chunk_(cc);
        for (const spatial::cube::face face : spatial::cube::faces) {
            renew_seam_(cc + spatial::cube::normal_offset(face), spatial::cube::opposite(face));
        }
    }
    check_support_near_(touched);
    return written;
}

auto world_grid::get_state(
    vec3i world_pos
) const -> voxel_state {
    const chunk* it = find_chunk(world_to_chunk_coord(world_pos));
    if (it == nullptr) {
        return voxel_state{};
    }
    return it->get_model()->get_state(
        world_to_local_coord(world_pos) / world_units_per_voxel_
    );
}

auto world_grid::set_state(
    vec3i world_pos, voxel_state state
) -> void {
    const auto cc = world_to_chunk_coord(world_pos);
    chunk* it = get_chunk(cc);
    if (it == nullptr) {
        return;
    }

    const auto lc = world_to_local_coord(world_pos) / world_units_per_voxel_;
    auto& voxels  = *it->get_model();
    if (voxels.get_state(lc) == state || voxels.is_empty(lc)) {
        return;
    }

    voxels.set_state(lc, state);
    redraw_chunk_(cc);
}

auto world_grid::cell_of(
    const vec3f& world_pos
) const -> vec3i {
    const auto vs = static_cast<float32>(world_units_per_voxel_);
    return {
        static_cast<int32>(std::floor(world_pos.x / vs)), static_cast<int32>(std::floor(world_pos.y / vs)),
        static_cast<int32>(std::floor(world_pos.z / vs))
    };
}

auto world_grid::chunk_holding_(
    vec3i at
) const -> const chunk* {
    const chunk* it = find_chunk(world_to_chunk_coord(at * world_units_per_voxel_));
    return it != nullptr ? it : nullptr;
}

auto world_grid::chunk_holding_(
    vec3i at
) -> chunk* {
    chunk* it = get_chunk(world_to_chunk_coord(at * world_units_per_voxel_));
    return it != nullptr ? it : nullptr;
}

auto world_grid::cell_at(
    vec3i at
) const -> std::optional<cell> {
    const vec3i chunk_coord = world_to_chunk_coord(at * world_units_per_voxel_);
    if (!column_chunks_.contains(vec2i{chunk_coord.x, chunk_coord.z})) {
        return std::nullopt;
    }

    if (const chunk* holder = chunk_holding_(at); holder != nullptr) {
        const voxel own = holder->get_voxel(world_to_local_coord(at * world_units_per_voxel_) / world_units_per_voxel_);
        if (!own.is_empty()) {
            return cell{.kind = occupant_kind::terrain, .look = own};
        }
        if (holder->fixture_at(world_to_local_coord(at * world_units_per_voxel_) / world_units_per_voxel_) !=
            invalid_entity) {
            return cell{.kind = occupant_kind::fixture};
        }
    }

    const vec3i support = at - vec3i{0, 1, 0};
    const chunk* ground = chunk_holding_(support);
    if (ground == nullptr) {
        return cell{};
    }
    const vec3i local = world_to_local_coord(support * world_units_per_voxel_) / world_units_per_voxel_;
    const uint8 form  = ground->get_volume()->cover().form_at(local);
    if (form == 0) {
        return cell{};
    }
    return cell{
        .kind = is_flower_form(form) ? occupant_kind::flower : occupant_kind::grass,
        .look = ground->get_voxel(local),
        .form = form,
    };
}

auto world_grid::plant_cover(
    vec3i at, uint8 form
) -> std::expected<void, std::string> {
    if (form == 0 || form > cover_form_count) {
        return std::unexpected{std::format("cover form {} is out of 1..{}", form, cover_form_count)};
    }
    const auto here = cell_at(at);
    if (!here) {
        return std::unexpected{"the column of the cell is not loaded"};
    }
    if (here->kind == occupant_kind::terrain) {
        return std::unexpected{"the cell is taken by terrain"};
    }
    if (here->kind == occupant_kind::fixture) {
        return std::unexpected{"the cell is taken by a fixture"};
    }
    const auto below = cell_at(at - vec3i{0, 1, 0});
    if (!below || below->kind != occupant_kind::terrain) {
        return std::unexpected{"there is no ground under the cell"};
    }
    set_cover_(at - vec3i{0, 1, 0}, form);
    return {};
}

auto world_grid::clear_cell(
    vec3i at
) -> void {
    const auto here = cell_at(at);
    if (!here) {
        return;
    }
    switch (here->kind) {
        case occupant_kind::terrain:
            set_voxel(at * world_units_per_voxel_, voxels::air);
            break;
        case occupant_kind::grass:
        case occupant_kind::flower:
            set_cover_(at - vec3i{0, 1, 0}, 0);
            break;
        case occupant_kind::fixture:
            break_fixture_(fixture_at(at));
            break;
        case occupant_kind::empty:
            break;
    }
}

// см. docs/architecture/world.md#мировая-сетка
auto world_grid::seat_fixture(
    entity owner
) -> bool {
    auto& reg            = world_->registry();
    auto* fixture        = reg.try_get<fixture_component>(owner);
    const auto* collider = reg.try_get<collider_component>(owner);
    const auto* placed   = reg.try_get<transform_component>(owner);
    if (fixture == nullptr || collider == nullptr || placed == nullptr || fixture->broken_) {
        return false;
    }
    if (fixture->seated_) {
        return true;
    }

    fixture_entry entry{.owner = owner};
    const quat turn    = placed->get_rotation();
    const vec3f scale  = placed->get_scale();
    const mat4f turned = math::rotation_matrix(turn);
    for (const collider_box& box : collider->boxes) {
        if ((box.layers & spatial_layer::solid) == 0) {
            continue;
        }
        const physics::oriented_box made{
            .center = placed->get_position() +
                (turned * vec3f{box.position.x * scale.x, box.position.y * scale.y, box.position.z * scale.z}),
            .axes = physics::axes_of(turn * box.rotation),
            .half = vec3f{box.size.x * scale.x, box.size.y * scale.y, box.size.z * scale.z} * 0.5f,
        };
        const spatial::aabb bounds = physics::bounds_of(made);
        entry.low  = entry.boxes.empty() ? bounds.min : math::min(entry.low, bounds.min);
        entry.high = entry.boxes.empty() ? bounds.max : math::max(entry.high, bounds.max);
        entry.boxes.push_back(made);
    }
    if (entry.boxes.empty()) {
        return false;
    }

    const auto unit  = static_cast<float32>(world_units_per_voxel_);
    const auto below = [&](float32 at) { return static_cast<int32>(std::floor(at / unit)); };
    entry.under_low  = {below(entry.low.x + fixture_edge), below(entry.low.y - fixture_edge), below(entry.low.z + fixture_edge)};
    entry.under_high = {below(entry.high.x - fixture_edge), entry.under_low.y, below(entry.high.z - fixture_edge)};

    const vec3i middle{
        below((entry.low.x + entry.high.x) * 0.5f), entry.under_low.y, below((entry.low.z + entry.high.z) * 0.5f)
    };
    const vec3i anchor_coord = world_to_chunk_coord(middle * world_units_per_voxel_);
    if (!column_chunks_.contains(vec2i{anchor_coord.x, anchor_coord.z})) {
        return false;
    }
    vec3i coord = anchor_coord;
    if (!chunks_.contains(coord)) {
        coord = world_to_chunk_coord((middle + vec3i{0, 1, 0}) * world_units_per_voxel_);
    }
    chunk* holder = get_chunk(coord);
    if (holder == nullptr) {
        return false;
    }

    const auto* layered = reg.try_get<spatial_component>(owner);
    entry.layer = static_cast<physics::layer_mask>(layered != nullptr ? layered->layer : spatial_layer::fixture);
    cover_cells_(entry, std::nullopt);
    note_fixture_chunks_(entry, coord);
    holder->seat_fixture(std::move(entry));
    fixture->chunk_  = coord;
    fixture->seated_ = true;
    check_support_near_(std::span{&coord, 1});
    return true;
}

auto world_grid::unseat_fixture(
    entity owner
) -> void {
    auto* fixture = world_->registry().try_get<fixture_component>(owner);
    if (fixture == nullptr || !fixture->seated_) {
        return;
    }
    fixture->seated_ = false;
    chunk* holder    = get_chunk(fixture->chunk_);
    if (holder == nullptr) {
        return;
    }
    if (const auto gone = holder->unseat_fixture(owner)) {
        uncover_cells_(*gone);
        note_fixture_chunks_(*gone, fixture->chunk_);
    }
}

auto world_grid::fixture_at(
    vec3i at
) const -> entity {
    const chunk* holder = chunk_holding_(at);
    return holder != nullptr
        ? holder->fixture_at(world_to_local_coord(at * world_units_per_voxel_) / world_units_per_voxel_)
        : invalid_entity;
}

auto world_grid::take_broken_fixtures() -> std::vector<entity> {
    return std::exchange(broken_fixtures_, {});
}

// см. docs/architecture/world.md#мировая-сетка
auto world_grid::carve(
    vec3i low, vec3i high
) -> uint32 {
    const auto unit = static_cast<float32>(world_units_per_voxel_);
    const vec3f from{static_cast<float32>(low.x) * unit, static_cast<float32>(low.y) * unit, static_cast<float32>(low.z) * unit};
    const vec3f to{
        static_cast<float32>(high.x + 1) * unit, static_cast<float32>(high.y + 1) * unit,
        static_cast<float32>(high.z + 1) * unit
    };
    const vec3i first = world_to_chunk_coord(low * world_units_per_voxel_) - vec3i{1, 1, 1};
    const vec3i last  = world_to_chunk_coord(high * world_units_per_voxel_) + vec3i{1, 1, 1};
    std::vector<entity> struck;
    for (int32 cy = first.y; cy <= last.y; ++cy) {
        for (int32 cz = first.z; cz <= last.z; ++cz) {
            for (int32 cx = first.x; cx <= last.x; ++cx) {
                const chunk* holder = find_chunk({cx, cy, cz});
                if (holder == nullptr) {
                    continue;
                }
                for (const fixture_entry& entry : holder->get_fixtures()) {
                    if (overlaps(entry.low, entry.high, from, to)) {
                        struck.push_back(entry.owner);
                    }
                }
            }
        }
    }
    for (const entity owner : struck) {
        break_fixture_(owner);
    }
    return fill_voxels(low, high, voxels::air);
}

auto world_grid::cells_of_(
    const fixture_entry& entry
) const -> std::pair<vec3i, vec3i> {
    const auto unit = static_cast<float32>(world_units_per_voxel_);
    const auto cell = [&](const vec3f& at) {
        return vec3i{
            static_cast<int32>(std::floor(at.x / unit)), static_cast<int32>(std::floor(at.y / unit)),
            static_cast<int32>(std::floor(at.z / unit))
        };
    };
    const vec3f edge{fixture_edge, fixture_edge, fixture_edge};
    return {cell(entry.low + edge), cell(entry.high - edge)};
}

auto world_grid::cover_cells_(
    const fixture_entry& entry, std::optional<vec3i> only_chunk
) -> void {
    const auto [low, high] = cells_of_(entry);
    for (int32 y = low.y; y <= high.y; ++y) {
        for (int32 z = low.z; z <= high.z; ++z) {
            for (int32 x = low.x; x <= high.x; ++x) {
                const vec3i at{x, y, z};
                const vec3i coord = world_to_chunk_coord(at * world_units_per_voxel_);
                if (only_chunk && coord != *only_chunk) {
                    continue;
                }
                if (chunk* holder = get_chunk(coord)) {
                    holder->cover(world_to_local_coord(at * world_units_per_voxel_) / world_units_per_voxel_, entry.owner);
                }
            }
        }
    }
}

auto world_grid::uncover_cells_(
    const fixture_entry& entry
) -> void {
    const auto [low, high] = cells_of_(entry);
    const vec3i first      = world_to_chunk_coord(low * world_units_per_voxel_);
    const vec3i last       = world_to_chunk_coord(high * world_units_per_voxel_);
    for (int32 cy = first.y; cy <= last.y; ++cy) {
        for (int32 cz = first.z; cz <= last.z; ++cz) {
            for (int32 cx = first.x; cx <= last.x; ++cx) {
                if (chunk* holder = get_chunk({cx, cy, cz})) {
                    holder->uncover(entry.owner);
                }
            }
        }
    }
}

auto world_grid::cover_from_neighbours_(
    vec3i chunk_coord
) -> void {
    for (int32 dy = -1; dy <= 1; ++dy) {
        for (int32 dz = -1; dz <= 1; ++dz) {
            for (int32 dx = -1; dx <= 1; ++dx) {
                if (dx == 0 && dy == 0 && dz == 0) {
                    continue;
                }
                const chunk* beside = find_chunk(chunk_coord + vec3i{dx, dy, dz});
                if (beside == nullptr) {
                    continue;
                }
                for (const fixture_entry& entry : beside->get_fixtures()) {
                    cover_cells_(entry, chunk_coord);
                }
            }
        }
    }
}

// см. docs/architecture/world.md#мировая-сетка
auto world_grid::check_support_near_(
    std::span<const vec3i> chunk_coords
) -> void {
    std::vector<vec3i> checked;
    for (const vec3i coord : chunk_coords) {
        for (const vec3i one : {coord, coord + vec3i{0, 1, 0}}) {
            if (std::ranges::find(checked, one) == checked.end()) {
                checked.push_back(one);
            }
        }
    }
    const auto solid_cell = [this](vec3i at) {
        const chunk* holder = chunk_holding_(at);
        return holder != nullptr &&
            !holder->get_voxel(world_to_local_coord(at * world_units_per_voxel_) / world_units_per_voxel_).is_empty();
    };
    for (const vec3i coord : checked) {
        chunk* holder = get_chunk(coord);
        if (holder == nullptr || holder->get_fixtures().empty()) {
            continue;
        }
        broken_scratch_.clear();
        holder->check_support(solid_cell, broken_scratch_);
        for (const fixture_entry& entry : broken_scratch_) {
            note_broken_(entry, coord);
        }
    }
}

auto world_grid::break_fixture_(
    entity owner
) -> void {
    const auto* fixture = world_->registry().try_get<fixture_component>(owner);
    if (fixture == nullptr || !fixture->seated_) {
        return;
    }
    const vec3i coord = fixture->chunk_;
    chunk* holder     = get_chunk(coord);
    if (holder == nullptr) {
        return;
    }
    if (const auto gone = holder->unseat_fixture(owner)) {
        note_broken_(*gone, coord);
    }
}

auto world_grid::note_broken_(
    const fixture_entry& entry, vec3i chunk_coord
) -> void {
    uncover_cells_(entry);
    if (auto* fixture = world_->registry().try_get<fixture_component>(entry.owner)) {
        fixture->seated_ = false;
        fixture->broken_ = true;
    }
    broken_fixtures_.push_back(entry.owner);
    note_fixture_chunks_(entry, chunk_coord);
}

// см. docs/architecture/world.md#журнал-занятости
auto world_grid::note_fixture_chunks_(
    const fixture_entry& entry, vec3i chunk_coord
) -> void {
    note_occupancy_change_({.chunk = chunk_coord});
    const auto [low, high] = cells_of_(entry);
    const vec3i first      = world_to_chunk_coord(low * world_units_per_voxel_);
    const vec3i last       = world_to_chunk_coord((high + vec3i{0, 1, 0}) * world_units_per_voxel_);
    for (int32 cy = first.y; cy <= last.y; ++cy) {
        for (int32 cz = first.z; cz <= last.z; ++cz) {
            for (int32 cx = first.x; cx <= last.x; ++cx) {
                if (const vec3i over{cx, cy, cz}; over != chunk_coord && chunks_.contains(over)) {
                    note_occupancy_change_({.chunk = over});
                }
            }
        }
    }
}

auto world_grid::set_cover_(
    vec3i support, uint8 form
) -> void {
    chunk* ground = chunk_holding_(support);
    if (ground == nullptr) {
        return;
    }
    const vec3i local = world_to_local_coord(support * world_units_per_voxel_) / world_units_per_voxel_;
    ground->get_volume()->cover().set(local, form);
}

auto world_grid::refresh_chunk(
    vec3i chunk_coord
) -> void {
    chunk* it = get_chunk(chunk_coord);
    if (it == nullptr) {
        return;
    }

    auto& c    = *it;
    auto& vol  = *c.get_volume();
    uint8 mask = 0;

    for (const spatial::cube::face face : spatial::cube::faces) {
        chunk* neighbor = get_chunk(chunk_coord + spatial::cube::normal_offset(face));
        if (neighbor == nullptr) {
            continue;
        }
        vol.set_boundary_slice(face, neighbor->get_volume()->voxels());
        mask |= spatial::cube::face_mask(face);
    }

    c.set_known_neighbors(mask);
    redraw_chunk_(chunk_coord);
}

auto world_grid::has_chunk(
    vec3i chunk_coord
) const -> bool {
    return chunks_.contains(chunk_coord);
}

auto world_grid::get_chunk(
    vec3i chunk_coord
) -> chunk* {
    const auto held = chunks_.find(chunk_coord);
    return held != nullptr ? held->get() : nullptr;
}

auto world_grid::find_chunk(
    vec3i chunk_coord
) const -> const chunk* {
    const auto held = chunks_.find(chunk_coord);
    return held != nullptr ? held->get() : nullptr;
}

auto world_grid::get_surface_voxel_y(
    int32 voxel_x, int32 voxel_z
) const -> std::optional<int32> {
    constexpr int32 s = chunk::size;

    auto floor_div = [](int32 a, int32 b) -> int32 { return a >= 0 ? a / b : (a - b + 1) / b; };
    int32 cx       = floor_div(voxel_x, s);
    int32 cz       = floor_div(voxel_z, s);
    vec2i col_coord{cx, cz};

    const std::vector<int32>* held_levels = column_chunks_.find(col_coord);
    if (held_levels == nullptr || held_levels->empty()) {
        return std::nullopt;
    }

    const auto& y_levels = *held_levels;

    int32 local_x = ((voxel_x % s) + s) % s;
    int32 local_z = ((voxel_z % s) + s) % s;

    for (auto it = y_levels.rbegin(); it != y_levels.rend(); ++it) {
        int32 cy = *it;
        vec3i chunk_coord{cx, cy, cz};
        const chunk* chunk_it = find_chunk(chunk_coord);
        if (chunk_it == nullptr) {
            continue;
        }

        for (int32 local_y = s - 1; local_y >= 0; --local_y) {
            if (!chunk_it->get_voxel(local_x, local_y, local_z).is_empty()) {
                return (cy * s) + local_y;
            }
        }
    }

    return std::nullopt;
}

auto world_grid::has_column(
    vec2i coord
) const -> bool {
    return column_chunks_.contains(coord);
}

auto world_grid::column_levels(
    vec2i coord
) const -> std::span<const int32> {
    const std::vector<int32>* levels = column_chunks_.find(coord);
    return levels != nullptr ? std::span<const int32>{*levels} : std::span<const int32>{};
}

auto world_grid::column_count() const -> uint32 {
    return column_chunks_.size();
}

auto world_grid::chunk_count() const -> uint32 {
    return chunks_.size();
}

auto world_grid::drawn_chunk_count() const -> uint32 {
    return drawn_chunks_;
}

auto world_grid::place_chunk(
    vec3i chunk_coord, std::shared_ptr<asset::chunk_volume> volume
) -> chunk* {
    auto [held, inserted] = chunks_.try_emplace(chunk_coord);
    if (inserted) {
        *held = std::make_unique<chunk>(*world_, chunk_coord, std::move(volume), world_units_per_voxel_);
        if ((*held)->is_drawn()) {
            ++drawn_chunks_;
        }
    }
    chunk* placed = held->get();
    note_occupancy_change_({.chunk = chunk_coord});
    cover_from_neighbours_(chunk_coord);

    return placed;
}

auto world_grid::register_column(
    vec2i coord, std::vector<int32> y_levels
) -> void {
    *column_chunks_.try_emplace(coord).first = std::move(y_levels);
}

auto world_grid::unload_column(
    vec2i coord
) -> void {
    if (const std::vector<int32>* levels = column_chunks_.find(coord); levels != nullptr) {
        for (int32 y : *levels) {
            vec3i chunk_coord{coord.x, y, coord.y};
            chunk* it = get_chunk(chunk_coord);
            if (it == nullptr) {
                continue;
            }
            if (it->is_drawn()) {
                --drawn_chunks_;
            }
            std::vector<entity> owners;
            for (const fixture_entry& entry : it->get_fixtures()) {
                owners.push_back(entry.owner);
            }
            for (const entity owner : owners) {
                unseat_fixture(owner);
            }
            chunks_.erase(chunk_coord);
            note_occupancy_change_({.chunk = chunk_coord});
        }
        column_chunks_.erase(coord);
    }
}

auto world_grid::occupancy_serial() const -> uint64 {
    return occupancy_first_serial_ + occupancy_log_.size();
}

auto world_grid::occupancy_changes_since(uint64 serial) const
    -> std::optional<std::span<const occupancy_change>> {
    if (serial < occupancy_first_serial_ || serial > occupancy_serial()) {
        return std::nullopt;
    }
    return std::span<const occupancy_change>{occupancy_log_}.subspan(
        static_cast<std::size_t>(serial - occupancy_first_serial_)
    );
}

auto world_grid::note_occupancy_change_(const occupancy_change& change) -> void {
    constexpr std::size_t kept_changes = 4096;

    if (occupancy_log_.size() >= kept_changes * 2) {
        occupancy_log_.erase(
            occupancy_log_.begin(),
            occupancy_log_.begin() + static_cast<std::ptrdiff_t>(kept_changes)
        );
        occupancy_first_serial_ += kept_changes;
    }
    occupancy_log_.push_back(change);
}

auto world_grid::world_units_per_voxel() const -> int32 {
    return world_units_per_voxel_;
}

auto world_grid::world_to_chunk_coord(
    vec3i world_pos
) const -> vec3i {
    const int32 s = chunk::size * world_units_per_voxel_;
    return {
        world_pos.x >= 0 ? world_pos.x / s : (world_pos.x - s + 1) / s,
        world_pos.y >= 0 ? world_pos.y / s : (world_pos.y - s + 1) / s,
        world_pos.z >= 0 ? world_pos.z / s : (world_pos.z - s + 1) / s
    };
}

auto world_grid::world_to_local_coord(
    vec3i world_pos
) const -> vec3i {
    const int32 s = chunk::size * world_units_per_voxel_;
    return {((world_pos.x % s) + s) % s, ((world_pos.y % s) + s) % s, ((world_pos.z % s) + s) % s};
}

auto world_grid::chunk_to_world_coord(
    vec3i chunk_coord
) const -> vec3i {
    const int32 s = chunk::size * world_units_per_voxel_;
    return {chunk_coord.x * s, chunk_coord.y * s, chunk_coord.z * s};
}

}  // namespace vw::ecs
