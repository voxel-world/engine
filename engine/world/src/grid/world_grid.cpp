module vw.world;

import std;
import vw.core;
import vw.world.content;
import :physics;

namespace vw::ecs {

auto world_grid::get_color(
    vec3i world_pos
) const -> color_id {
    auto cc         = world_to_chunk_coord(world_pos);
    const chunk* it = find_chunk(cc);
    if (it == nullptr) {
        return absent_voxel(cc).color;
    }
    auto lc = world_to_local_coord(world_pos);
    return it->get_color(lc / world_units_per_voxel_);
}

auto world_grid::get_voxel(
    vec3i world_pos
) const -> voxel {
    const vec3i coord = world_to_chunk_coord(world_pos);
    const chunk* it   = find_chunk(coord);
    if (it == nullptr) {
        return absent_voxel(coord);
    }
    return it->get_voxel(world_to_local_coord(world_pos) / world_units_per_voxel_);
}

// см. docs/architecture/world.md#мировая-сетка
auto world_grid::renew_seam_(
    vec3i chunk_coord, spatial::cube::face face
) -> void {
    chunk* it     = get_chunk(chunk_coord);
    chunk* source = get_chunk(chunk_coord + spatial::cube::normal_offset(face));
    if (it == nullptr || source == nullptr) {
        return;
    }
    it->get_volume()->set_boundary_slice(
        face,
        source->get_volume()->stationary_voxels(),
        world_->catalog().materials.swaying(),
        world_->catalog().materials.simulated()
    );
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
    if (held.is_drawn()) {
        world_->registry().request_change<model_component>(held.get_entity());
    }
}

auto world_grid::get_state(
    vec3i world_pos
) const -> voxel_state {
    const chunk* it = find_chunk(world_to_chunk_coord(world_pos));
    if (it == nullptr) {
        return voxel_state{};
    }
    return it->get_volume()->read_voxels().state_at(
        world_to_local_coord(world_pos) / world_units_per_voxel_
    );
}

auto world_grid::cell_of(
    const vec3f& world_pos
) const -> vec3i {
    const auto vs = static_cast<float32>(world_units_per_voxel_);
    return {
        static_cast<int32>(std::floor(world_pos.x / vs)),
        static_cast<int32>(std::floor(world_pos.y / vs)),
        static_cast<int32>(std::floor(world_pos.z / vs))
    };
}

auto world_grid::cell_at(
    vec3i at
) const -> std::optional<cell> {
    const vec3i chunk_coord{at.x >> 6, at.y >> 6, at.z >> 6};
    if (!chunk_known(chunk_coord)) {
        return std::nullopt;
    }

    if (const color_id own = matter_at(at).color; !own.is_empty()) {
        return cell{.kind = occupant_kind::terrain, .look = own};
    }
    if (fixture_at(at) != invalid_entity) {
        return cell{.kind = occupant_kind::fixture};
    }

    const uint8 form = cover_at(at);
    if (form == 0) {
        return cell{};
    }
    const color_id ground = matter_at(at - vec3i{0, 1, 0}).color;
    if (ground.is_empty()) {
        return cell{};
    }
    return cell{
        .kind = is_flower_form(form) ? occupant_kind::flower : occupant_kind::grass,
        .look = ground,
        .form = form,
    };
}

auto world_grid::plant_cover(
    vec3i at, uint8 form
) -> std::expected<void, std::string> {
    if (form == 0 || form > cover_form_count) {
        return std::unexpected{
            std::format("cover form {} is out of 1..{}", form, cover_form_count)
        };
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
    if (at.y == std::numeric_limits<int32>::min()) {
        return std::unexpected{"there is no ground under the cell"};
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
            set_voxel(at * world_units_per_voxel_, color_ids::air);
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

auto world_grid::set_cover_(
    vec3i support, uint8 form
) -> void {
    if (support.y == std::numeric_limits<int32>::max()) {
        return;
    }
    const auto at     = support + vec3i{0, 1, 0};
    const auto before = cover_at(at);
    if (before != form && placements_.set_cover(at, form)) {
        world_edit_batch direct;
        auto& batch = publishing_ ? *publishing_ : direct;
        batch.cover.push_back({at, before, form});
        const vec3i coord{support.x >> 6, support.y >> 6, support.z >> 6};
        if (!std::ranges::contains(batch.chunks, coord, &chunk_delta::coord)) {
            batch.chunks.push_back({.coord = coord});
        }
        if (!publishing_) {
            publish_edits_(batch);
        }
    }
}

auto world_grid::export_cover_payload(
    vec3i support_chunk
) const -> ::vw::content::cover_layer {
    std::vector<::vw::content::cover_layer::entry> entries;
    const auto view = read_cover(support_chunk);
    entries.reserve(view.size());
    view.for_each([&](const cover_entry& entry) {
        entries.push_back({.support = entry.support, .form = entry.form});
    });
    return ::vw::content::cover_layer{entries};
}

auto world_grid::stage_cover_payload_(
    vec3i source_chunk, const ::vw::content::cover_layer& payload
) -> void {
    if (payload.empty()) {
        return;
    }
    *pending_cover_.try_emplace(source_chunk).first = payload;
    pending_cover_columns_.try_emplace({source_chunk.x, source_chunk.z})
        .first->push_back(source_chunk.y);
}

auto world_grid::flush_cover_payloads_(
    vec2i column
) -> void {
    auto* pending = pending_cover_columns_.find(column);
    if (pending == nullptr) {
        return;
    }
    auto levels = std::move(*pending);
    pending_cover_columns_.erase(column);
    for (const int32 y : levels) {
        const vec3i coord{column.x, y, column.y};
        auto* stored = pending_cover_.find(coord);
        if (stored == nullptr) {
            continue;
        }
        auto payload = std::move(*stored);
        pending_cover_.erase(coord);
        import_cover_payload_(coord, payload);
    }
}

auto world_grid::clear_pending_cover_(
    vec2i column
) -> void {
    const auto* levels = pending_cover_columns_.find(column);
    if (levels == nullptr) {
        return;
    }
    for (const int32 y : *levels) {
        pending_cover_.erase({column.x, y, column.y});
    }
    pending_cover_columns_.erase(column);
}

auto world_grid::import_cover_payload_(
    vec3i source_chunk, const ::vw::content::cover_layer& payload
) -> void {
    cover_import_scratch_.clear();
    const auto existing = read_cover(source_chunk);
    cover_import_scratch_.reserve(existing.size() + payload.size());
    existing.for_each([&](const cover_entry& entry) { cover_import_scratch_.push_back(entry); });
    const auto initial = cover_import_scratch_.size();
    const world_read_context context{*this};
    const auto* ground = find_chunk(source_chunk);
    payload.for_each([&](const ::vw::content::cover_layer::entry& entry) {
        const auto reject = [&](cover_import_reason reason) {
            cover_import_reports_.push_back(
                {.source_chunk = source_chunk,
                 .support      = entry.support,
                 .form         = entry.form,
                 .reason       = reason}
            );
        };
        const auto local = entry.support;
        if (local.x < 0 || local.y < 0 || local.z < 0 || local.x >= chunk::size ||
            local.y >= chunk::size || local.z >= chunk::size) {
            reject(cover_import_reason::invalid_support);
            return;
        }
        const std::array<int64, 3> wide{
            int64{source_chunk.x} * chunk::size + local.x,
            int64{source_chunk.y} * chunk::size + local.y,
            int64{source_chunk.z} * chunk::size + local.z
        };
        for (const auto axis : wide) {
            if (axis < std::numeric_limits<int32>::min() ||
                axis > std::numeric_limits<int32>::max()) {
                reject(cover_import_reason::invalid_support);
                return;
            }
        }
        if (wide[1] == std::numeric_limits<int32>::max()) {
            reject(cover_import_reason::invalid_support);
            return;
        }
        if (entry.form == 0 || entry.form > cover_form_count) {
            reject(cover_import_reason::invalid_form);
            return;
        }
        if (!context.has_column({source_chunk.x, source_chunk.z})) {
            reject(cover_import_reason::unknown_column);
            return;
        }
        const vec3i support{
            static_cast<int32>(wide[0]), static_cast<int32>(wide[1]), static_cast<int32>(wide[2])
        };
        const vec3i occupied = support + vec3i{0, 1, 0};
        if (ground == nullptr || ground->get_color(local).is_empty()) {
            reject(cover_import_reason::missing_support);
            return;
        }
        const auto* terrain =
            context.find_chunk({occupied.x >> 6, occupied.y >> 6, occupied.z >> 6});
        if (terrain != nullptr &&
            !terrain->get_color({occupied.x & 63, occupied.y & 63, occupied.z & 63}).is_empty()) {
            reject(cover_import_reason::terrain);
            return;
        }
        if (fixture_at(occupied).is_valid()) {
            reject(cover_import_reason::fixture);
            return;
        }
        if (cover_at(occupied) != 0) {
            reject(cover_import_reason::duplicate);
            return;
        }
        cover_import_scratch_.push_back({.support = local, .form = entry.form});
    });
    if (cover_import_scratch_.size() != initial &&
        !placements_.replace_cover(source_chunk, cover_import_scratch_)) {
        std::terminate();
    }
}

auto world_grid::reconcile_buried_cover_(
    vec3i terrain_chunk
) -> void {
    const auto* terrain = find_chunk(terrain_chunk);
    if (terrain == nullptr) {
        return;
    }
    placement_cover_scratch_.clear();
    const auto inspect = [&](vec3i source_chunk) {
        read_cover(source_chunk).for_each([&](const cover_entry& entry) {
            const std::array<int64, 3> occupied{
                int64{source_chunk.x} * chunk::size + entry.support.x,
                int64{source_chunk.y} * chunk::size + entry.support.y + 1,
                int64{source_chunk.z} * chunk::size + entry.support.z
            };
            if ((occupied[1] >> 6) != terrain_chunk.y) {
                return;
            }
            const vec3i cell{
                static_cast<int32>(occupied[0]),
                static_cast<int32>(occupied[1]),
                static_cast<int32>(occupied[2])
            };
            if (!terrain->get_color({cell.x & 63, cell.y & 63, cell.z & 63}).is_empty()) {
                placement_cover_scratch_.push_back(cell);
                cover_import_reports_.push_back(
                    {.source_chunk = source_chunk,
                     .support      = entry.support,
                     .form         = entry.form,
                     .reason       = cover_import_reason::terrain}
                );
            }
        });
    };
    inspect(terrain_chunk);
    if (terrain_chunk.y > std::numeric_limits<int32>::min()) {
        inspect(terrain_chunk - vec3i{0, 1, 0});
    }
    if (!placement_cover_scratch_.empty()) {
        world_edit_batch direct;
        auto* previous = std::exchange(publishing_, publishing_ ? publishing_ : &direct);
        for (const auto cell : placement_cover_scratch_) {
            clear_cover_at_(cell);
        }
        publishing_ = previous;
        if (!previous) {
            publish_edits_(direct);
        }
    }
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
        vol.set_boundary_slice(
            face,
            neighbor->get_volume()->stationary_voxels(),
            world_->catalog().materials.swaying(),
            world_->catalog().materials.simulated()
        );
        mask |= spatial::cube::face_mask(face);
    }

    c.set_known_neighbors(mask);
    redraw_chunk_(chunk_coord);
}

auto world_grid::has_chunk(
    vec3i chunk_coord
) const -> bool {
    return chunks_.find(chunk_coord) != nullptr;
}

auto world_grid::get_chunk(
    vec3i chunk_coord
) -> chunk* {
    return chunks_.find(chunk_coord);
}

auto world_grid::find_chunk(
    vec3i chunk_coord
) const -> const chunk* {
    return chunks_.find(chunk_coord);
}

auto world_grid::get_surface_voxel_y(
    int32 voxel_x, int32 voxel_z
) const -> std::optional<int32> {
    constexpr int32 s = chunk::size;

    auto floor_div = [](int32 a, int32 b) -> int32 { return a >= 0 ? a / b : (a - b + 1) / b; };
    int32 cx       = floor_div(voxel_x, s);
    int32 cz       = floor_div(voxel_z, s);
    const vec2i column{cx, cz};
    const int32 local_x = ((voxel_x % s) + s) % s;
    const int32 local_z = ((voxel_z % s) + s) % s;

    const auto* record = known_columns_.find(column);
    const auto levels  = column_levels(column);
    const auto tops    = tops_of(column);
    for (int32 cy = ::vw::content::world_chunk_max_y; cy >= ::vw::content::world_chunk_min_y;
         --cy) {
        const bool placed = std::ranges::binary_search(levels, cy);
        if (const chunk* held = placed ? find_chunk({cx, cy, cz}) : nullptr; held != nullptr) {
            for (int32 local_y = s - 1; local_y >= 0; --local_y) {
                if (!held->get_color(local_x, local_y, local_z).is_empty()) {
                    return (cy * s) + local_y;
                }
            }
            continue;
        }
        if (record == nullptr) {
            continue;
        }
        if (!record->stone_at(cy).is_empty()) {
            return (cy * s) + s - 1;
        }
        if (!record->data().has(cy)) {
            continue;
        }
        if (tops == nullptr || tops->unresolved().has(cy)) {
            return std::nullopt;
        }
        const int32 top = tops->at(local_x, local_z);
        if (top >= (cy + 1) * s) {
            return std::nullopt;
        }
        if (top >= cy * s) {
            return top;
        }
    }

    return std::nullopt;
}

auto world_grid::has_column(
    vec2i coord
) const -> bool {
    return known_columns_.contains(coord);
}

auto world_grid::chunk_kind(
    vec3i chunk_coord
) const -> world_chunk_kind {
    if (find_chunk(chunk_coord) != nullptr) {
        return world_chunk_kind::data;
    }
    if (!::vw::content::inside_world(chunk_coord)) {
        return world_chunk_kind::air;
    }
    const auto* known = known_columns_.find({chunk_coord.x, chunk_coord.z});
    if (known == nullptr || known->data().has(chunk_coord.y)) {
        return world_chunk_kind::unknown;
    }
    return known->stone().has(chunk_coord.y) ? world_chunk_kind::stone : world_chunk_kind::air;
}

auto world_grid::absent_voxel(
    vec3i chunk_coord
) const -> voxel {
    const auto* known = known_columns_.find({chunk_coord.x, chunk_coord.z});
    return known != nullptr ? known->stone_at(chunk_coord.y) : voxel{};
}

auto world_grid::matter_at(
    vec3i cell
) const -> voxel {
    const vec3i coord{cell.x >> 6, cell.y >> 6, cell.z >> 6};
    const chunk* held = find_chunk(coord);
    return held != nullptr ?
        held->get_voxel({cell.x & 63, cell.y & 63, cell.z & 63}) :
        absent_voxel(coord);
}

auto world_grid::absent_sky(
    vec3i chunk_coord
) const -> uint8 {
    constexpr uint8 open_sky = ::vw::content::light_field::max_level;
    if (chunk_coord.y < ::vw::content::world_chunk_min_y) {
        return 0;
    }
    if (const auto held = air_sky_.find(chunk_coord);
        held != air_sky_.end() && held->second.is_uniform()) {
        return held->second.uniform_level();
    }
    const auto* known = known_columns_.find({chunk_coord.x, chunk_coord.z});
    if (known == nullptr) {
        return open_sky;
    }
    if (known->stone().has(chunk_coord.y)) {
        return 0;
    }
    if (const auto tops = tops_.find({chunk_coord.x, chunk_coord.z}); tops != tops_.end()) {
        return tops->second->low() >= ((chunk_coord.y + 1) * chunk::size) - 1 ? uint8{0} : open_sky;
    }
    const auto lowest = (known->data() | known->stone()).lowest();
    return lowest && chunk_coord.y < *lowest ? uint8{0} : open_sky;
}

auto world_grid::sky_of(
    vec3i chunk_coord
) const -> const ::vw::content::light_field* {
    if (const auto* held = find_chunk(chunk_coord)) {
        return held->get_volume() != nullptr ? held->get_volume()->light() : nullptr;
    }
    const auto found = air_sky_.find(chunk_coord);
    return found != air_sky_.end() ? &found->second : nullptr;
}

auto world_grid::set_air_sky(
    vec3i chunk_coord, ::vw::content::light_field field
) -> void {
    air_sky_.insert_or_assign(chunk_coord, std::move(field));
}

auto world_grid::edit_air_sky(
    vec3i chunk_coord
) -> ::vw::content::light_field* {
    const auto found = air_sky_.find(chunk_coord);
    return found != air_sky_.end() ? &found->second : nullptr;
}

auto world_grid::take_air_sky(
    vec3i chunk_coord
) -> std::optional<::vw::content::light_field> {
    auto held = air_sky_.extract(chunk_coord);
    return held.empty() ? std::nullopt : std::optional{std::move(held.mapped())};
}

auto world_grid::tops_of(
    vec2i column
) const -> ::vw::content::top_map_ptr {
    const auto found = tops_.find(column);
    return found != tops_.end() ? found->second : nullptr;
}

auto world_grid::edit_tops(
    vec2i column
) -> ::vw::content::top_map* {
    const auto found = tops_.find(column);
    if (found == tops_.end()) {
        return nullptr;
    }
    if (found->second.use_count() > 1) {
        found->second = std::make_shared<::vw::content::top_map>(*found->second);
    }
    return found->second.get();
}

auto world_grid::set_tops(
    vec2i column, ::vw::content::top_map_ptr tops
) -> void {
    tops_.insert_or_assign(column, std::make_shared<::vw::content::top_map>(*tops));
}

auto world_grid::drop_tops(
    vec2i column
) -> void {
    tops_.erase(column);
}

auto world_grid::column_record_of(
    vec2i column
) const -> const ::vw::content::column_record* {
    return known_columns_.find(column);
}

auto world_grid::forget_record(
    vec3i chunk_coord
) -> bool {
    auto* known = known_columns_.find({chunk_coord.x, chunk_coord.z});
    if (known == nullptr || has_chunk(chunk_coord) || !known->data().has(chunk_coord.y)) {
        return false;
    }
    known->set_air(chunk_coord.y);
    cells_.residency_changed();
    ++topology_revision_;
    for (const spatial::cube::face face : spatial::cube::faces) {
        static_cast<void>(bare_stone(chunk_coord + spatial::cube::normal_offset(face)));
    }
    return true;
}

auto world_grid::has_tile(
    ::vw::content::tile_coord tile
) const -> bool {
    return known_columns_.contains(tile * ::vw::content::tile_chunks);
}

auto world_grid::set_tile_directory(
    ::vw::content::tile_coord tile, const ::vw::content::tile_directory& directory
) -> void {
    constexpr int32 side  = ::vw::content::tile_chunks;
    const vec2i origin    = tile * side;
    const auto& materials = world_->catalog().materials;
    const auto load       = materials.swaying() | materials.simulated();
    for (int32 lz = 0; lz < side; ++lz) {
        for (int32 lx = 0; lx < side; ++lx) {
            const vec2i coord = origin + vec2i{lx, lz};
            auto known        = directory.column(lx, lz);
            for (int32 y = ::vw::content::world_chunk_min_y;
                 load.any() && y <= ::vw::content::world_chunk_max_y;
                 ++y) {
                if (known.stone().has(y) && load.test(known.stone_at(y).material.value)) {
                    known.set_data(y);
                }
            }
            if (const auto* resident = column_chunks_.find(coord)) {
                for (const int32 y : *resident) {
                    if (!known.stone().has(y) ||
                        !find_chunk({coord.x, y, coord.y})->is_bared_stone()) {
                        known.set_data(y);
                    }
                }
            }
            const bool was_known                     = has_column(coord);
            *known_columns_.try_emplace(coord).first = std::move(known);
            if (!was_known) {
                note_column_known_(coord);
            }
        }
    }
    for (int32 lz = -1; lz <= side; ++lz) {
        for (int32 lx = -1; lx <= side; ++lx) {
            bare_stone_beside_air_(origin + vec2i{lx, lz});
        }
    }
    ++topology_revision_;
}

auto world_grid::forget_tile(
    ::vw::content::tile_coord tile
) -> void {
    constexpr int32 side = ::vw::content::tile_chunks;
    for (int32 lz = 0; lz < side; ++lz) {
        for (int32 lx = 0; lx < side; ++lx) {
            const vec2i coord{(tile.x * side) + lx, (tile.y * side) + lz};
            if (known_columns_.erase(coord)) {
                note_occupancy_change_({.chunk = {coord.x, 0, coord.y}, .whole_column = true});
            }
        }
    }
    ++topology_revision_;
}

auto world_grid::note_column_known_(
    vec2i coord
) -> void {
    cells_.residency_changed();
    note_occupancy_change_({.chunk = {coord.x, 0, coord.y}, .whole_column = true});
    reconcile_fixture_column_(coord);
    flush_cover_payloads_(coord);
}

auto world_grid::column_levels(
    vec2i coord
) const -> std::span<const int32> {
    const std::vector<int32>* levels = column_chunks_.find(coord);
    return levels != nullptr ? std::span<const int32>{*levels} : std::span<const int32>{};
}

auto world_grid::column_count() const -> uint32 {
    return known_columns_.size();
}

auto world_grid::chunk_count() const -> uint32 {
    return chunks_.size();
}

auto world_grid::drawn_chunk_count() const -> uint32 {
    return drawn_chunks_;
}

auto world_grid::ensure_chunk(
    vec3i chunk_coord
) -> chunk* {
    if (auto* held = get_chunk(chunk_coord)) {
        return held;
    }
    const auto kind = chunk_kind(chunk_coord);
    if (kind == world_chunk_kind::stone) {
        return bare_stone(chunk_coord);
    }
    if (!::vw::content::inside_world(chunk_coord) || kind != world_chunk_kind::air) {
        return nullptr;
    }
    auto draft = ::vw::content::model_draft::create({chunk::size, chunk::size, chunk::size});
    if (!draft) {
        return nullptr;
    }
    auto owner = world_->system<model_system>().store().create_dynamic(std::move(*draft));
    if (!owner) {
        return nullptr;
    }
    auto volume = std::make_shared<::vw::content::chunk_volume>(owner->handle());
    if (const auto* sky = sky_of(chunk_coord)) {
        volume->set_light(*sky);
    } else {
        volume->set_light(::vw::content::light_field{absent_sky(chunk_coord)});
    }
    return place_chunk(chunk_coord, std::move(volume), std::move(*owner));
}

auto world_grid::place_chunk(
    vec3i chunk_coord,
    std::shared_ptr<::vw::content::chunk_volume> volume,
    ::vw::content::model_owner owner
) -> chunk* {
    chunk* placed = chunks_.find(chunk_coord);
    if (placed == nullptr) {
        placed = insert_chunk_(chunk_coord, std::move(volume), std::move(owner));
        if (auto* known = known_columns_.find({chunk_coord.x, chunk_coord.z})) {
            known->set_data(chunk_coord.y);
        }
    }
    note_occupancy_change_({.chunk = chunk_coord});
    cells_.residency_changed();
    reconcile_fixture_chunk_(chunk_coord);
    reconcile_buried_cover_(chunk_coord);
    if (has_column({chunk_coord.x, chunk_coord.z})) {
        reconcile_fixture_support_(chunk_coord);
        flush_cover_payloads_({chunk_coord.x, chunk_coord.z});
    }

    return placed;
}

auto world_grid::insert_chunk_(
    vec3i chunk_coord,
    std::shared_ptr<::vw::content::chunk_volume> volume,
    ::vw::content::model_owner owner
) -> chunk* {
    auto prepared = std::make_unique<chunk>(
        *world_, chunk_coord, volume, world_units_per_voxel_, std::move(owner)
    );
    stage_cover_payload_(chunk_coord, volume->cover_payload());
    auto [held, inserted] = chunks_.insert(chunk_coord, std::move(prepared));
    if (!inserted) {
        std::terminate();
    }
    ++topology_revision_;
    if (held->is_drawn()) {
        ++drawn_chunks_;
    }
    auto& levels        = *column_chunks_.try_emplace({chunk_coord.x, chunk_coord.z}).first;
    const auto position = std::ranges::lower_bound(levels, chunk_coord.y);
    if (position == levels.end() || *position != chunk_coord.y) {
        levels.insert(position, chunk_coord.y);
    }
    return held;
}

auto world_grid::bare_stone(
    vec3i chunk_coord
) -> chunk* {
    if (auto* held = get_chunk(chunk_coord)) {
        return held;
    }
    if (chunk_kind(chunk_coord) != world_chunk_kind::stone) {
        return nullptr;
    }
    auto draft = ::vw::content::model_draft::create({chunk::size, chunk::size, chunk::size});
    if (!draft || !draft->fill(absent_voxel(chunk_coord))) {
        return nullptr;
    }
    auto owner = world_->system<model_system>().store().create_dynamic(std::move(*draft));
    if (!owner) {
        return nullptr;
    }
    auto volume = std::make_shared<::vw::content::chunk_volume>(owner->handle());
    volume->set_light(::vw::content::light_field{0});
    for (const spatial::cube::face face : spatial::cube::faces) {
        const vec3i at = chunk_coord + spatial::cube::normal_offset(face);
        if (const chunk* beside = find_chunk(at)) {
            volume->set_boundary_slice(
                face,
                beside->get_volume()->stationary_voxels(),
                world_->catalog().materials.swaying(),
                world_->catalog().materials.simulated()
            );
            continue;
        }
        const auto kind = chunk_kind(at);
        if (kind == world_chunk_kind::stone) {
            volume->set_boundary_stone(face);
        } else if (kind == world_chunk_kind::air) {
            volume->set_boundary_air(face);
        }
    }
    chunk* placed        = insert_chunk_(chunk_coord, std::move(volume), std::move(*owner));
    placed->bared_stone_ = true;
    bared_.push_back(chunk_coord);
    return placed;
}

auto world_grid::bare_stone_around(
    vec3i chunk_coord, uint8 faces
) -> void {
    const chunk* held = find_chunk(chunk_coord);
    if (held == nullptr || held->is_solid()) {
        return;
    }
    for (const spatial::cube::face face : spatial::cube::faces) {
        const vec3i at = chunk_coord + spatial::cube::normal_offset(face);
        if ((faces & spatial::cube::face_mask(face)) == 0 ||
            chunk_kind(at) != world_chunk_kind::stone ||
            held->get_volume()->closes_face(face, world_->catalog().materials.swaying())) {
            continue;
        }
        static_cast<void>(bare_stone(at));
    }
}

auto world_grid::take_bared() -> std::vector<vec3i> {
    return std::exchange(bared_, {});
}

auto world_grid::bare_stone_beside_air_(
    vec2i column
) -> void {
    auto* known = known_columns_.find(column);
    if (known == nullptr || !known->stone().any()) {
        return;
    }
    const auto open = known->air();
    auto touched    = open.raised() | open.lowered();
    touched.set(::vw::content::world_chunk_max_y);
    for (const vec2i side : {vec2i{-1, 0}, vec2i{1, 0}, vec2i{0, -1}, vec2i{0, 1}}) {
        const vec2i at = column + side;
        if (const auto* beside = known_columns_.find(at)) {
            touched = touched | beside->air();
        } else if (!::vw::content::inside_world_columns(at)) {
            touched = ~::vw::content::level_set{};
        }
    }
    known->set_data(known->stone() & touched);
}

auto world_grid::register_column(
    vec2i coord, std::vector<int32> y_levels
) -> void {
    const bool was_known = has_column(coord);
    ::vw::content::column_record known;
    for (const int32 y : y_levels) {
        known.set_data(y);
    }
    if (const auto* resident = column_chunks_.find(coord)) {
        for (const int32 y : *resident) {
            known.set_data(y);
        }
    }
    *known_columns_.try_emplace(coord).first = known;
    cells_.residency_changed();
    ++topology_revision_;
    if (!was_known) {
        note_column_known_(coord);
    } else {
        reconcile_fixture_column_(coord);
        flush_cover_payloads_(coord);
    }
}

auto world_grid::unload_chunk(
    vec3i chunk_coord
) -> std::unique_ptr<chunk> {
    chunk* it = get_chunk(chunk_coord);
    if (it == nullptr) {
        return nullptr;
    }
    const vec2i column{chunk_coord.x, chunk_coord.z};
    const bool untouched = it->is_bared_stone() && read_cover(chunk_coord).empty();
    placements_.erase_cover_chunk(chunk_coord);
    pending_cover_.erase(chunk_coord);
    if (auto* pending = pending_cover_columns_.find(column)) {
        std::erase(*pending, chunk_coord.y);
        if (pending->empty()) {
            pending_cover_columns_.erase(column);
        }
    }
    if (it->is_drawn()) {
        --drawn_chunks_;
    }
    if (auto* known = known_columns_.find(column); known != nullptr && !untouched) {
        known->set_data(chunk_coord.y);
    }
    forget_motion_(chunk_coord);
    auto retired = chunks_.take(chunk_coord);
    if (retired->activity().any()) {
        cells_.forget(chunk_coord);
    }
    if (auto* levels = column_chunks_.find(column)) {
        std::erase(*levels, chunk_coord.y);
        if (levels->empty()) {
            column_chunks_.erase(column);
        }
    }
    ++topology_revision_;
    note_occupancy_change_({.chunk = chunk_coord});
    unload_fixture_chunk_(chunk_coord);
    return retired;
}

auto world_grid::unload_column(
    vec2i coord
) -> void {
    if (const std::vector<int32>* levels = column_chunks_.find(coord); levels != nullptr) {
        const std::vector<int32> resident = *levels;
        for (const int32 y : resident) {
            unload_chunk({coord.x, y, coord.y});
        }
    }
    placements_.erase_cover_column(coord);
    clear_pending_cover_(coord);
    if (known_columns_.erase(coord)) {
        ++topology_revision_;
        note_occupancy_change_({.chunk = {coord.x, 0, coord.y}, .whole_column = true});
    }
}

auto world_grid::occupancy_serial() const -> uint64 {
    return occupancy_first_serial_ + occupancy_log_.size();
}

auto world_grid::occupancy_changes_since(
    uint64 serial
) const -> std::optional<std::span<const occupancy_change>> {
    if (serial < occupancy_first_serial_ || serial > occupancy_serial()) {
        return std::nullopt;
    }
    return std::span<const occupancy_change>{occupancy_log_}.subspan(
        static_cast<std::size_t>(serial - occupancy_first_serial_)
    );
}

auto world_grid::note_occupancy_change_(
    const occupancy_change& change
) -> void {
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
