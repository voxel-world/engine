module vw.world;

import std;
import vw.core;
import vw.world.content;

namespace vw::ecs {

namespace {

auto next_fixture_lifetime() -> uint64 {
    static std::atomic<uint64> next{1};
    return next.fetch_add(1, std::memory_order_relaxed);
}

}  // namespace

world_grid_system::world_grid_system(
    world& w
)
    : world_(&w) {}

world_grid_system::~world_grid_system() = default;

world_grid_system::world_grid_system(
    world_grid_system&& other
) noexcept
    : world_{other.world_}
    , boundary_requests_{std::move(other.boundary_requests_)}
    , boundary_next_{other.boundary_next_}
    , context_epoch_{other.context_epoch_}
    , fixture_hosts_{std::move(other.fixture_hosts_)}
    , columns_{std::move(other.columns_)}
    , saver_{std::move(other.saver_)}
    , fixture_kinds_{std::move(other.fixture_kinds_)}
    , fixture_codecs_{std::move(other.fixture_codecs_)}
    , stored_fixtures_{std::move(other.stored_fixtures_)}
    , orphan_fixtures_{std::move(other.orphan_fixtures_)}
    , stats_{other.stats_}
    , light_settings_{other.light_settings_} {
    wire_saver_();
}

auto world_grid_system::operator=(
    world_grid_system&& other
) noexcept -> world_grid_system& {
    if (this != &other) {
        shutdown();
        world_           = other.world_;
        fixture_hosts_   = std::move(other.fixture_hosts_);
        columns_         = std::move(other.columns_);
        saver_           = std::move(other.saver_);
        fixture_kinds_   = std::move(other.fixture_kinds_);
        fixture_codecs_  = std::move(other.fixture_codecs_);
        stored_fixtures_ = std::move(other.stored_fixtures_);
        orphan_fixtures_ = std::move(other.orphan_fixtures_);
        stats_           = other.stats_;
        light_settings_  = other.light_settings_;
        wire_saver_();
    }
    return *this;
}

auto world_grid_system::fixture_host_(
    entity owner
) const -> world_grid* {
    return owner.index < fixture_hosts_.size() && fixture_hosts_[owner.index].owner == owner ?
        fixture_hosts_[owner.index].host :
        nullptr;
}

auto world_grid_system::bind_fixture_host_(
    entity owner, world_grid& host
) -> void {
    if (owner.index >= fixture_hosts_.size()) {
        fixture_hosts_.resize(static_cast<std::size_t>(owner.index) + 1);
    }
    fixture_hosts_[owner.index] = {.owner = owner, .host = &host};
}

auto world_grid_system::unbind_fixture_host_(
    entity owner, const world_grid& host
) -> void {
    if (fixture_host_(owner) == &host) {
        fixture_hosts_[owner.index] = {};
    }
}

auto world_grid_system::set_saver(
    std::unique_ptr<chunk_saver> saver
) -> void {
    save_all();
    saver_ = std::move(saver);
    wire_saver_();
    if (saver_ && columns_.grid) {
        columns_.active_columns.for_each([&](vec2i coord) {
            if (columns_.grid->has_column(coord)) {
                saver_->adopt(*columns_.grid, coord);
            }
        });
    }
}

auto world_grid_system::wire_saver_() -> void {
    if (saver_) {
        saver_->set_fixture_source(
            [this](vec3i chunk_coord) { return stored_fixture_records(chunk_coord); },
            [this](vec3i chunk_coord) {
                return fixture_records_hash(stored_fixture_records(chunk_coord));
            }
        );
        saver_->set_light_pending([this](vec2i column) {
            const auto& layer = columns_;
            if (layer.unlit_columns.contains(column) ||
                (layer.baker && layer.baker->is_pending(column)) || layer.relight.backlog() > 0) {
                return true;
            }
            if (!layer.grid) {
                return false;
            }
            const auto unseen = layer.grid->occupancy_changes_since(layer.light_since);
            if (!unseen) {
                return true;
            }
            return std::ranges::any_of(*unseen, [&](const occupancy_change& change) {
                return !change.whole_column && std::abs(change.chunk.x - column.x) <= 1 &&
                    std::abs(change.chunk.z - column.y) <= 1;
            });
        });
    }
}

auto world_grid_system::saver() -> chunk_saver* {
    return saver_.get();
}

auto world_grid_system::saver() const -> const chunk_saver* {
    return saver_.get();
}

auto world_grid_system::save_all() -> void {
    if (!saver_) {
        return;
    }
    if (columns_.grid) {
        saver_->flush_all(*columns_.grid);
    }
    saver_->wait();
}

auto world_grid_system::set_grid(
    std::unique_ptr<world_grid> grid
) -> void {
    save_all();
    drop_all_fixtures_();
    ++context_epoch_;
    clear_grid_transient_state_(columns_);
    columns_.grid        = std::move(grid);
    columns_.reseeded    = true;
    columns_.light_since = columns_.grid ? columns_.grid->occupancy_serial() : 0;
}

auto world_grid_system::set_loader(
    std::unique_ptr<chunk_loader> loader
) -> void {
    clear_loader_transient_state_(columns_);
    columns_.baker.reset();
    columns_.loader   = std::move(loader);
    columns_.reseeded = true;
    if (columns_.loader) {
        columns_.baker   = std::make_unique<light_baker>(columns_.loader->executor());
        columns_.relight = {};
        relight_every_column_(columns_);
    }
}

auto world_grid_system::grid() -> world_grid* {
    return columns_.grid.get();
}

auto world_grid_system::grid() const -> const world_grid* {
    return columns_.grid.get();
}

auto world_grid_system::loader() -> chunk_loader* {
    return columns_.loader.get();
}

auto world_grid_system::loader() const -> const chunk_loader* {
    return columns_.loader.get();
}

auto world_grid_system::has_grid() const -> bool {
    return columns_.grid != nullptr;
}

auto world_grid_system::has_loader() const -> bool {
    return columns_.loader != nullptr;
}

auto world_grid_system::get_loader_stats() const -> column_gen_stats {
    return columns_.loader ? columns_.loader->get_gen_stats() : column_gen_stats{};
}

auto world_grid_system::get_loader_task_stats() const -> task_group_stats {
    return columns_.loader ? columns_.loader->get_task_stats() : task_group_stats{};
}

auto world_grid_system::get_stats() const -> const world_grid_system_stats& {
    return stats_;
}

auto world_grid_system::shutdown() -> void {
    save_all();
    drop_all_fixtures_();
    saver_.reset();
    ++context_epoch_;
    clear_grid_transient_state_(columns_);
    columns_.baker.reset();
    columns_.grid.reset();
    columns_.loader.reset();
}

auto world_grid_system::request_boundary_refresh(
    std::span<const entity> entities
) -> void {
    boundary_requests_.insert(boundary_requests_.end(), entities.begin(), entities.end());
}

auto world_grid_system::update(
    float32 dt
) -> void {
    seat_fixtures_();
    if (!columns_.grid || !columns_.loader) {
        boundary_requests_.clear();
        boundary_next_ = 0;
        return;
    }

    stats_.stage_ms           = 0.0F;
    stats_.integrate_ms       = 0.0F;
    stats_.request_columns_ms = 0.0F;

    auto& reg = world_->registry();

    run_layer_(columns_);
    settle_retired_(columns_);
    if (saver_) {
        saver_->scan(*columns_.grid, world_->resource<frame_budget>(), dt);
    }
    restore_boundaries_();
    stats_.light_ms = measure_ms([&] { light_world_(columns_); });
    update_grid_stats_();

    const bool view_changed =
        !reg.requested<world_view_component>().empty() && process_dirty_entities_();
    const bool view_moved = std::exchange(columns_.reseeded, false) || view_changed;

    if (view_moved) {
        stats_.rebuild_active_ms = measure_ms([&] { rebuild_active_set_(); });

        stats_.unload_ms = measure_ms([&] { unload_inactive_columns_(columns_); });

        std::swap(columns_.active_columns, columns_.pending_active_columns);
        rebuild_pending_requests_(columns_, columns_.camera_column);
        stats_.active_count = static_cast<uint32>(columns_.active_columns.size());
    }

    reg.clear_requested<world_view_component>();
}

// см. docs/architecture/world.md#мировая-сетка
auto world_grid_system::seat_fixtures_() -> void {
    if (!columns_.grid) {
        return;
    }
    world_->registry().for_each<fixture_component>(
        [&](entity ent, const fixture_component& fixture) {
            if (!fixture.is_seated() && !fixture.is_broken() && !fixture.seating_suppressed_) {
                static_cast<void>(columns_.grid->seat_fixture(ent));
            }
        }
    );
}

auto world_grid_system::run_layer_(
    column_layer& layer
) -> void {
    if (layer.grid == nullptr || layer.loader == nullptr) {
        return;
    }

    stats_.stage_ms += measure_ms([&] { stage_completed_columns_(layer); });
    stats_.integrate_ms += measure_ms([&] { integrate_completed_columns_(layer); });
    stats_.request_columns_ms += measure_ms([&] { dispatch_column_requests_(layer); });
}

namespace {

// см. docs/architecture/world.md#мировая-сетка
constexpr vec2i column_neighbor_offsets[4] = {{1, 0}, {-1, 0}, {0, 1}, {0, -1}};
}  // namespace

auto world_grid_system::fill_face_(
    column_layer& layer,
    ::vw::content::chunk_volume& vol,
    vec3i chunk_coord,
    spatial::cube::face face
) -> bool {
    const auto at = chunk_coord + spatial::cube::normal_offset(face);

    if (auto neighbor = model_at_(layer, at); neighbor.valid()) {
        vol.set_boundary_slice(face, neighbor, world_->catalog().materials.swaying());
        return true;
    }

    const auto top = column_top_(layer, vec2i{at.x, at.z});
    if (top.has_value() && at.y > *top) {
        vol.set_boundary_air(face);
        return true;
    }

    return false;
}

auto world_grid_system::refresh_boundary_(
    column_layer& layer, vec3i chunk_coord
) -> bool {
    auto* placed = layer.grid->get_chunk(chunk_coord);
    if (placed == nullptr) {
        return false;
    }

    auto& vol = *placed->get_volume();

    bool filled = false;
    for (const spatial::cube::face face : spatial::cube::faces) {
        if (vol.has_boundary_slice(face)) {
            continue;
        }
        if (fill_face_(layer, vol, chunk_coord, face)) {
            filled = true;
        }
    }

    return filled;
}

auto world_grid_system::restore_boundaries_() -> void {
    if (columns_.grid == nullptr) {
        return;
    }

    auto& reg = world_->registry();

    stats_.boundary_restored = 0;

    static constexpr float32 own_ms = 0.1F;
    budget_slice slice{world_->resource<frame_budget>(), own_ms};
    for (; boundary_next_ < boundary_requests_.size() && !slice.exhausted(); ++boundary_next_) {
        const entity ent = boundary_requests_[boundary_next_];
        if (!reg.has<transform_component>(ent)) {
            continue;
        }

        const auto at = reg.get<transform_component>(ent).get_position();
        const auto cc = columns_.grid->world_to_chunk_coord(
            vec3i{static_cast<int32>(at.x), static_cast<int32>(at.y), static_cast<int32>(at.z)}
        );

        auto* placed = columns_.grid->get_chunk(cc);
        if (placed == nullptr || placed->get_entity() != ent) {
            continue;
        }

        if (refresh_boundary_(columns_, cc)) {
            ++stats_.boundary_restored;
            slice.done_one();
        }
    }
    if (boundary_next_ == boundary_requests_.size()) {
        boundary_requests_.clear();
        boundary_next_ = 0;
    }
}

auto world_grid_system::column_available_(
    column_layer& layer, vec2i coord
) const -> bool {
    return layer.staged_columns.contains(coord) || layer.grid->has_column(coord);
}

auto world_grid_system::within_draw_(
    const column_layer& layer, vec2i coord
) const -> bool {
    const auto d = coord - layer.camera_column;
    return std::abs(d.x) <= layer.draw_distance && std::abs(d.y) <= layer.draw_distance;
}

auto world_grid_system::column_ready_(
    column_layer& layer, vec2i coord
) const -> bool {
    return std::ranges::all_of(column_neighbor_offsets, [&](vec2i offset) -> bool {
        return column_available_(layer, coord + offset);
    });
}

auto world_grid_system::queue_if_ready_(
    column_layer& layer, vec2i coord
) -> void {
    const auto it = layer.staged_columns.find(coord);
    if (it == layer.staged_columns.end()) {
        return;
    }

    if (it->second->get_phase() == column_phase::complete) {
        return;
    }
    if (it->second->get_all_chunk_data().empty() || !column_ready_(layer, coord)) {
        return;
    }

    it->second->set_phase(column_phase::complete);
    layer.ready_columns.push_back(coord);
}

auto world_grid_system::column_top_(
    column_layer& layer, vec2i coord
) -> std::optional<int32> {
    if (const auto it = layer.staged_columns.find(coord); it != layer.staged_columns.end()) {
        const auto& chunks = it->second->get_all_chunk_data();
        if (chunks.empty()) {
            return std::nullopt;
        }
        return chunks.begin()->first;
    }

    const auto levels = layer.grid->column_levels(coord);
    if (levels.empty()) {
        return std::nullopt;
    }
    return levels.back();
}

auto world_grid_system::stage_completed_columns_(
    column_layer& layer
) -> void {
    static constexpr float32 own_ms = 0.15F;
    budget_slice slice{world_->resource<frame_budget>(), own_ms};
    while (!slice.exhausted()) {
        auto draft = layer.loader->try_pop_completed();
        if (!draft) {
            break;
        }
        slice.done_one();

        const auto coord = draft->coord;
        if (!layer.active_columns.contains(coord) &&
            !layer.pending_active_columns.contains(coord)) {
            continue;
        }

        auto& store = world_->system<model_system>().store();
        auto col    = std::make_unique<gen_column>(coord.x, coord.y);
        for (auto& chunk : draft->chunks) {
            auto published = std::move(chunk).publish(store);
            if (!published) {
                std::terminate();
            }
            col->create_chunk(published->coord.y, std::move(*published));
        }
        col->set_phase(column_phase::terrain);
        layer.staged_columns[coord] = std::move(col);

        queue_if_ready_(layer, coord);
        for (auto offset : column_neighbor_offsets) {
            queue_if_ready_(layer, coord + offset);
        }
    }
}

auto world_grid_system::model_at_(
    column_layer& layer, vec3i chunk_coord
) const -> ::vw::content::model_view {
    if (auto* placed = layer.grid->get_chunk(chunk_coord)) {
        return placed->get_volume()->read_voxels();
    }

    const auto it = layer.staged_columns.find(vec2i{chunk_coord.x, chunk_coord.z});
    if (it == layer.staged_columns.end()) {
        return {};
    }

    const auto* data = it->second->get_chunk_data(chunk_coord.y);
    return data != nullptr ? data->volume->read_voxels() : ::vw::content::model_view{};
}

auto world_grid_system::next_column_to_integrate_(
    column_layer& layer
) -> std::optional<vec2i> {
    if (layer.ready_columns.empty()) {
        return std::nullopt;
    }
    // см. docs/architecture/world.md#мировая-сетка
    const auto nearest =
        std::ranges::min_element(layer.ready_columns, {}, [&layer](vec2i at) -> int64 {
            const vec2i away = at - layer.camera_column;
            return (int64{away.x} * away.x) + (int64{away.y} * away.y);
        });
    const auto coord = *nearest;
    *nearest         = layer.ready_columns.back();
    layer.ready_columns.pop_back();
    return coord;
}

auto world_grid_system::refill_edited_sides_(
    column_layer& layer, gen_column& column
) -> void {
    const auto changes = layer.grid->occupancy_changes_since(layer.faced_since);
    auto& chunks       = column.get_all_chunk_data();

    if (!changes) {
        for (auto& [y, cd] : chunks) {
            for (const spatial::cube::face face : spatial::cube::faces) {
                static_cast<void>(fill_face_(layer, *cd.volume, cd.coord, face));
            }
        }
        return;
    }

    const vec2i own = column.get_coord();
    for (const occupancy_change& change : *changes) {
        for (const spatial::cube::face face : spatial::cube::faces) {
            const vec3i step = spatial::cube::normal_offset(face);
            if (step.y != 0 || change.chunk.x != own.x + step.x ||
                change.chunk.z != own.y + step.z) {
                continue;
            }
            if (change.whole_column) {
                for (auto& [y, cd] : chunks) {
                    static_cast<void>(fill_face_(layer, *cd.volume, cd.coord, face));
                }
            } else if (auto* cd = column.get_chunk_data(change.chunk.y)) {
                static_cast<void>(fill_face_(layer, *cd->volume, cd->coord, face));
            }
        }
    }
}

// см. docs/architecture/world.md#мировая-сетка
auto world_grid_system::integrate_completed_columns_(
    column_layer& layer
) -> void {
    static constexpr float32 own_ms = 0.15F;

    budget_slice slice{world_->resource<frame_budget>(), own_ms};

    float32 boundary_from_total = 0.0f;
    float32 chunk_create_total  = 0.0f;

    while (!slice.exhausted()) {
        if (!layer.integrating) {
            layer.integrating   = next_column_to_integrate_(layer);
            layer.faced_through = std::nullopt;
            layer.faced_since   = layer.grid->occupancy_serial();
            if (!layer.integrating) {
                break;
            }
        }

        const vec2i coord = *layer.integrating;
        const auto it     = layer.staged_columns.find(coord);
        if (it == layer.staged_columns.end() || !within_draw_(layer, coord)) {
            layer.integrating.reset();
            continue;
        }
        if (!column_ready_(layer, coord)) {
            it->second->set_phase(column_phase::terrain);
            layer.integrating.reset();
            continue;
        }

        auto& chunks = it->second->get_all_chunk_data();
        const auto next =
            layer.faced_through ? chunks.upper_bound(*layer.faced_through) : chunks.begin();
        if (next != chunks.end()) {
            auto& [y, cd] = *next;
            boundary_from_total += measure_ms([&] -> auto {
                for (const spatial::cube::face face : spatial::cube::faces) {
                    static_cast<void>(fill_face_(layer, *cd.volume, cd.coord, face));
                }
            });
            layer.faced_through = y;
            slice.done_one();
            continue;
        }

        boundary_from_total +=
            measure_ms([&] -> auto { refill_edited_sides_(layer, *it->second); });

        auto col = std::move(it->second);
        layer.staged_columns.erase(it);
        layer.integrating.reset();

        std::vector<int32> y_levels;
        std::vector<std::pair<vec3i, std::vector<::vw::content::fixture_record>>> arrived;
        bool arrived_lit = !col->get_all_chunk_data().empty();
        for (auto& [y, cd] : col->get_all_chunk_data()) {
            if (!cd.fixtures.empty()) {
                arrived.emplace_back(cd.coord, std::move(cd.fixtures));
            }
            arrived_lit = arrived_lit && cd.volume != nullptr && cd.volume->is_lit();
            chunk_create_total += measure_ms([&] -> auto {
                layer.grid->place_chunk(cd.coord, std::move(cd.volume), std::move(cd.owner));
            });
            y_levels.push_back(y);
        }

        std::sort(y_levels.begin(), y_levels.end());
        layer.grid->register_column(coord, std::move(y_levels));
        const auto beside_unlit = [&] {
            for (int32 dz = -1; dz <= 1; ++dz) {
                for (int32 dx = -1; dx <= 1; ++dx) {
                    const vec2i near{coord.x + dx, coord.y + dz};
                    if (near != coord &&
                        (layer.unlit_columns.contains(near) || layer.baker->is_pending(near))) {
                        return true;
                    }
                }
            }
            return false;
        };
        if (arrived_lit && layer.loader->source() != nullptr && beside_unlit()) {
            layer.lit_arrivals.push_back(coord);
            layer.unlit_columns.insert(coord);
        } else if (arrived_lit) {
            layer.lit_arrivals.push_back(coord);
        } else {
            layer.unlit_columns.insert(coord);
            if (layer.loader->source() != nullptr) {
                for (int32 dz = -1; dz <= 1; ++dz) {
                    for (int32 dx = -1; dx <= 1; ++dx) {
                        const vec2i near{coord.x + dx, coord.y + dz};
                        if (layer.grid->has_column(near)) {
                            layer.unlit_columns.insert(near);
                        }
                    }
                }
            }
        }
        for (const auto& [chunk_coord, records] : arrived) {
            spawn_fixtures_(chunk_coord, records);
        }
        if (saver_) {
            saver_->adopt(*layer.grid, coord);
        }
        slice.done_one();
    }

    stats_.boundary_from_ms = boundary_from_total;
    stats_.chunk_create_ms  = chunk_create_total;
}

auto world_grid_system::dispatch_column_requests_(
    column_layer& layer
) -> void {
    static constexpr int32 max_requests_per_frame = 8;

    // см. docs/architecture/world.md#мировая-сетка
    static constexpr uint32 max_columns_in_flight = 96;

    const uint32 in_flight = layer.loader->pending_count();

    int32 requests = 0;
    while (!layer.pending_requests.empty() && requests < max_requests_per_frame &&
           in_flight < max_columns_in_flight) {
        auto coord = layer.pending_requests.back();
        layer.pending_requests.pop_back();
        if (layer.loader->request(coord)) {
            ++requests;
        }
    }
}

auto world_grid_system::update_grid_stats_() -> void {
    stats_.active_count = static_cast<uint32>(columns_.active_columns.size());
    stats_.pending_count =
        columns_.loader->pending_count() + static_cast<uint32>(columns_.demotions.size());
    stats_.loaded_count      = columns_.grid->chunk_count();
    stats_.drawn_count       = columns_.grid->drawn_chunk_count();
    stats_.staged_count      = static_cast<uint32>(columns_.staged_columns.size());
    stats_.ready_count       = static_cast<uint32>(columns_.ready_columns.size());
    stats_.light_unlit       = static_cast<uint32>(columns_.unlit_columns.size());
    stats_.light_baking      = columns_.baker ? columns_.baker->pending_count() : 0U;
    stats_.light_backlog     = columns_.relight.backlog();
    stats_.rebuild_active_ms = 0.0f;
    stats_.unload_ms         = 0.0f;
}

auto world_grid_system::process_dirty_entities_() -> bool {
    auto& reg         = world_->registry();
    bool chunks_dirty = false;
    for (auto ent : reg.requested<world_view_component>()) {
        if (process_dirty_entity_(ent)) {
            chunks_dirty = true;
        }
        reg.notify_changed<world_view_component>(ent);
    }
    return chunks_dirty;
}

auto world_grid_system::rebuild_active_set_() -> void {
    columns_.pending_active_columns = {
        .middle = columns_.camera_column,
        .reach  = columns_.draw_distance + apron_columns,
    };
}

auto world_grid_system::demote_column_(
    column_layer& layer, vec2i coord
) -> void {
    if (saver_) {
        saver_->flush_column(*layer.grid, coord);
    }
    auto col = std::make_unique<gen_column>(coord.x, coord.y);

    for (int32 y : layer.grid->column_levels(coord)) {
        const vec3i chunk_coord{coord.x, y, coord.y};
        if (auto* placed = layer.grid->get_chunk(chunk_coord)) {
            auto version = world_->system<model_system>().capture(placed->get_entity());
            if (!version) {
                std::terminate();
            }
            auto volume = std::make_shared<::vw::content::chunk_volume>(
                placed->get_volume()->clone_terrain()
            );
            volume->set_cover_payload(layer.grid->export_cover_payload(chunk_coord));
            if (!volume->retain_voxels(std::move(*version))) {
                std::terminate();
            }
            col->create_chunk(y, chunk_data{chunk_coord, std::move(volume)});
        }
    }

    retire_column_(layer, coord, false);

    col->set_phase(column_phase::terrain);
    layer.staged_columns[coord] = std::move(col);
}

auto world_grid_system::retire_column_(
    column_layer& layer, vec2i coord, bool drop_fixtures
) -> void {
    if (saver_) {
        saver_->flush_column(*layer.grid, coord);
    }
    if (drop_fixtures) {
        drop_fixtures_(coord);
    }
    for (int32 y : layer.grid->column_levels(coord)) {
        if (const auto* placed = layer.grid->get_chunk({coord.x, y, coord.y})) {
            layer.retired_volumes.push_back(placed->get_volume());
        }
    }
    layer.grid->unload_column(coord);
}

auto world_grid_system::settle_retired_(
    column_layer& layer
) -> void {
    static constexpr float32 own_ms = 0.1F;
    budget_slice slice{world_->resource<frame_budget>(), own_ms};
    while (!slice.exhausted()) {
        if (!layer.demotions.empty()) {
            const vec2i coord = layer.demotions.back();
            layer.demotions.pop_back();
            if (layer.active_columns.contains(coord) && !within_draw_(layer, coord) &&
                layer.grid->has_column(coord)) {
                demote_column_(layer, coord);
            }
        } else if (!layer.retired_columns.empty()) {
            layer.retired_columns.pop_back();
        } else if (!layer.retired_volumes.empty()) {
            layer.retired_volumes.pop_back();
        } else {
            break;
        }
        slice.done_one();
    }
}

auto world_grid_system::unload_inactive_columns_(
    column_layer& layer
) -> void {
    layer.active_columns.for_each([&](vec2i coord) {
        if (!layer.pending_active_columns.contains(coord)) {
            retire_column_(layer, coord);
        } else if (!within_draw_(layer, coord) && layer.grid->has_column(coord)) {
            layer.demotions.push_back(coord);
        }
    });

    std::erase_if(layer.staged_columns, [this, &layer](auto& entry) -> bool {
        if (layer.pending_active_columns.contains(entry.first)) {
            return false;
        }
        drop_fixtures_(entry.first);
        layer.retired_columns.push_back(std::move(entry.second));
        return true;
    });

    std::erase_if(layer.ready_columns, [&layer](vec2i coord) -> bool {
        return !layer.staged_columns.contains(coord);
    });

    for (const auto& [coord, col] : layer.staged_columns) {
        queue_if_ready_(layer, coord);

        if (col->get_phase() == column_phase::complete && within_draw_(layer, coord) &&
            std::ranges::find(layer.ready_columns, coord) == layer.ready_columns.end()) {
            layer.ready_columns.push_back(coord);
        }
    }
}

template <typename C>
    requires std::same_as<C, fixture_component>
auto world_grid_system::on_add(
    entity e
) -> void {
    if (auto* host = fixture_host_(e)) {
        host->unseat_fixture(e);
    }
    if (auto* fixture = world_->registry().try_get<fixture_component>(e)) {
        fixture->seated_             = false;
        fixture->broken_             = false;
        fixture->seating_suppressed_ = false;
        fixture->lifetime_           = next_fixture_lifetime();
        fixture->chunk_              = {};
    }
}

template void world_grid_system::on_add<fixture_component>(entity);

template <typename C>
    requires std::same_as<C, fixture_component>
auto world_grid_system::on_remove(
    entity e
) -> void {
    if (auto* host = fixture_host_(e)) {
        host->unseat_fixture(e);
    }
}

template void world_grid_system::on_remove<fixture_component>(entity);

template <typename C>
    requires std::same_as<C, world_view_component>
auto world_grid_system::on_remove(
    entity e
) -> void {
    world_->registry().remove<viewer_chunk_component>(e);
}

template void world_grid_system::on_remove<world_view_component>(entity);

auto world_grid_system::process_dirty_entity_(
    entity ent
) -> bool {
    auto& reg = world_->registry();
    if (!reg.has<world_view_component>(ent) || !reg.has<transform_component>(ent)) {
        return false;
    }

    const auto& wv = reg.get<world_view_component>(ent);
    const auto& tc = reg.get<transform_component>(ent);
    auto pos       = tc.get_position();

    auto new_chunk_coord = columns_.grid->world_to_chunk_coord(
        {static_cast<int32>(pos.x), static_cast<int32>(pos.y), static_cast<int32>(pos.z)}
    );

    auto* placed       = reg.try_get<viewer_chunk_component>(ent);
    const bool changed = placed == nullptr || placed->chunk_coord.x != new_chunk_coord.x ||
        placed->chunk_coord.z != new_chunk_coord.z;
    if (placed == nullptr) {
        reg.add(ent, viewer_chunk_component{.chunk_coord = new_chunk_coord});
    } else {
        placed->chunk_coord = new_chunk_coord;
    }

    columns_.camera_column = {new_chunk_coord.x, new_chunk_coord.z};
    columns_.draw_distance = static_cast<int32>(wv.view_distance);

    return changed;
}

auto world_grid_system::rebuild_pending_requests_(
    column_layer& layer, vec2i camera_column
) -> void {
    layer.pending_requests.clear();

    layer.active_columns.for_each([&](vec2i coord) {
        if (!column_available_(layer, coord) && !layer.loader->is_pending(coord)) {
            layer.pending_requests.push_back(coord);
        }
    });

    std::sort(
        layer.pending_requests.begin(),
        layer.pending_requests.end(),
        [&camera_column](const vec2i& a, const vec2i& b) {
            auto da     = a - camera_column;
            auto db     = b - camera_column;
            auto dist_a = da.x * da.x + da.y * da.y;
            auto dist_b = db.x * db.x + db.y * db.y;
            return dist_a > dist_b;
        }
    );
}

auto world_grid_system::clear_grid_transient_state_(
    column_layer& layer
) -> void {
    layer.pending_requests.clear();
    layer.staged_columns.clear();
    layer.ready_columns.clear();
    layer.integrating.reset();
    layer.demotions.clear();
    layer.unlit_columns.clear();
    layer.lit_arrivals.clear();
    layer.relight.clear();
    layer.active_columns         = {};
    layer.pending_active_columns = {};
}

auto world_grid_system::clear_loader_transient_state_(
    column_layer& layer
) -> void {
    layer.pending_requests.clear();
}

auto world_grid_system::get_light_latency() const -> std::pair<float32, float32> {
    return columns_.baker ? columns_.baker->latency() : std::pair<float32, float32>{};
}

auto world_grid_system::light_settled() const -> bool {
    return stats_.light_unlit == 0 && stats_.light_baking == 0 && stats_.light_backlog == 0;
}

auto world_grid_system::light_world_(
    column_layer& layer
) -> void {
    if (layer.grid == nullptr || layer.baker == nullptr) {
        return;
    }

    follow_light_edits_(layer);
    apply_light_bakes_(layer);
    request_light_bakes_(layer);
    stats_.light_relit = layer.relight.run(*layer.grid, light_settings_);
}

auto world_grid_system::relight_every_column_(
    column_layer& layer
) -> void {
    if (layer.grid == nullptr) {
        return;
    }
    layer.active_columns.for_each([&](vec2i coord) {
        if (layer.grid->has_column(coord)) {
            layer.unlit_columns.insert(coord);
        }
    });
}

auto world_grid_system::follow_light_edits_(
    column_layer& layer
) -> void {
    const auto changes = layer.grid->occupancy_changes_since(layer.light_since);
    layer.light_since  = layer.grid->occupancy_serial();

    const auto rebake_around = [&](vec2i coord) -> void {
        for (int32 dz = -1; dz <= 1; ++dz) {
            for (int32 dx = -1; dx <= 1; ++dx) {
                const vec2i near{coord.x + dx, coord.y + dz};
                if (layer.grid->has_column(near)) {
                    layer.unlit_columns.insert(near);
                }
            }
        }
    };

    const auto arrivals = std::exchange(layer.lit_arrivals, {});
    if (!changes) {
        layer.relight.clear();
        relight_every_column_(layer);
        return;
    }

    for (const occupancy_change& change : *changes) {
        if (change.whole_column) {
            continue;
        }

        const vec2i coord{change.chunk.x, change.chunk.z};
        if (layer.unlit_columns.contains(coord) || std::ranges::contains(arrivals, coord)) {
            continue;
        }

        auto* held = layer.grid->get_chunk(change.chunk);
        if (held == nullptr || held->get_volume() == nullptr ||
            held->get_volume()->is_lit() == false) {
            continue;
        }

        if (change.whole_chunk) {
            rebake_around(coord);
        } else {
            layer.relight.note_cell(change.position);
        }
    }
}

auto world_grid_system::apply_light_bakes_(
    column_layer& layer
) -> void {
    while (auto result = layer.baker->try_pop()) {
        if (!layer.grid->has_column(result->coord)) {
            continue;
        }

        bool stale = false;
        for (std::size_t i = 0; i < result->fields.size(); ++i) {
            const vec3i at{
                result->coord.x, result->bottom + static_cast<int32>(i), result->coord.y
            };
            auto* held = layer.grid->get_chunk(at);
            const uint64 now =
                held != nullptr ? held->get_volume()->read_voxels().revision() : uint64{0};
            if (now != result->revisions[i]) {
                stale = true;
                break;
            }
        }

        for (const auto& near : result->neighbours) {
            if (stale) {
                break;
            }
            const auto* volume = volume_at_(layer, near.chunk);
            stale = volume != nullptr && volume->read_voxels().revision() != near.revision;
        }

        if (stale) {
            layer.unlit_columns.insert(result->coord);
            continue;
        }

        for (std::size_t i = 0; i < result->fields.size(); ++i) {
            const vec3i at{
                result->coord.x, result->bottom + static_cast<int32>(i), result->coord.y
            };
            if (auto* held = layer.grid->get_chunk(at); held != nullptr) {
                held->get_volume()->set_light(std::move(result->fields[i]));
            }
        }
    }
}

auto world_grid_system::levels_at_(
    column_layer& layer, vec2i coord
) const -> std::vector<int32> {
    if (const auto it = layer.staged_columns.find(coord); it != layer.staged_columns.end()) {
        std::vector<int32> levels;
        for (const auto& [y, cd] : it->second->get_all_chunk_data()) {
            levels.push_back(y);
        }
        std::ranges::sort(levels);
        return levels;
    }

    const auto levels = layer.grid->column_levels(coord);
    return {levels.begin(), levels.end()};
}

auto world_grid_system::volume_at_(
    column_layer& layer, vec3i chunk_coord
) const -> const ::vw::content::chunk_volume* {
    const ::vw::content::chunk_volume* volume = nullptr;
    if (auto* placed = layer.grid->get_chunk(chunk_coord)) {
        volume = placed->get_volume().get();
    } else if (const auto it = layer.staged_columns.find(vec2i{chunk_coord.x, chunk_coord.z});
               it != layer.staged_columns.end()) {
        if (const auto* data = it->second->get_chunk_data(chunk_coord.y)) {
            volume = data->volume.get();
        }
    }

    return volume;
}

auto world_grid_system::snapshot_at_(
    column_layer& layer, vec3i chunk_coord
) const -> ::vw::content::model_snapshot {
    const auto* volume = volume_at_(layer, chunk_coord);
    if (volume == nullptr) {
        return {};
    }

    auto taken = volume->retained_voxels().valid() ?
        volume->retained_voxels().retain() :
        volume->voxel_resource().snapshot();
    return taken ? std::move(*taken) : ::vw::content::model_snapshot{};
}

auto world_grid_system::light_request_(
    column_layer& layer, vec2i coord
) const -> std::optional<light_bake_request> {
    std::array<std::vector<int32>, 9> levels;
    int32 bottom = std::numeric_limits<int32>::max();

    for (int32 dz = -1; dz <= 1; ++dz) {
        for (int32 dx = -1; dx <= 1; ++dx) {
            const vec2i near{coord.x + dx, coord.y + dz};
            if (!column_available_(layer, near)) {
                return std::nullopt;
            }

            auto& own = levels[static_cast<std::size_t>(((dz + 1) * 3) + (dx + 1))];
            own       = levels_at_(layer, near);
            if (!own.empty()) {
                bottom = std::min(bottom, own.front());
            }
        }
    }

    if (levels[4].empty()) {
        return std::nullopt;
    }

    light_bake_request job;
    job.coord  = coord;
    job.bottom = bottom;

    for (std::size_t slot = 0; slot < 9; ++slot) {
        const vec2i near{
            coord.x + (static_cast<int32>(slot % 3) - 1),
            coord.y + (static_cast<int32>(slot / 3) - 1)
        };
        auto& stack = job.stacks[slot];
        if (levels[slot].empty()) {
            continue;
        }

        stack.resize(static_cast<std::size_t>(levels[slot].back() - bottom + 1));
        for (const int32 y : levels[slot]) {
            auto taken = snapshot_at_(layer, {near.x, y, near.y});
            if (!taken.valid()) {
                continue;
            }
            stack[static_cast<std::size_t>(y - bottom)] = taken.read();
            if (slot != 4) {
                job.neighbours.push_back({
                    .chunk    = {near.x, y, near.y},
                    .revision = taken.read().revision(),
                });
            }
            job.held.push_back(std::move(taken));
        }
    }

    const auto& middle = job.stacks[4];
    job.revisions.resize(middle.size(), 0);
    for (std::size_t i = 0; i < middle.size(); ++i) {
        if (middle[i].valid()) {
            job.revisions[i] = middle[i].revision();
        }
    }
    return job;
}

auto world_grid_system::request_light_bakes_(
    column_layer& layer
) -> void {
    static constexpr int32 requests_per_frame = 4;

    std::erase_if(layer.unlit_columns, [&](vec2i coord) -> bool {
        return !layer.grid->has_column(coord);
    });

    std::vector<vec2i> order;
    for (const vec2i coord : layer.unlit_columns) {
        if (!layer.baker->is_pending(coord)) {
            order.push_back(coord);
        }
    }
    std::ranges::sort(order, {}, [&layer](vec2i at) -> int64 {
        const vec2i away = at - layer.camera_column;
        return (int64{away.x} * away.x) + (int64{away.y} * away.y);
    });

    int32 sent = 0;
    for (const vec2i coord : order) {
        if (sent >= requests_per_frame ||
            layer.baker->pending_count() >= light_settings_.columns_in_flight) {
            break;
        }

        auto job = light_request_(layer, coord);
        if (!job) {
            continue;
        }
        if (layer.baker->request(std::move(*job))) {
            layer.unlit_columns.erase(coord);
            ++sent;
        }
    }
}

namespace {

auto destroy_fixture_tree(
    world& w, entity root
) -> void {
    std::vector<entity> doomed{root};
    for (std::size_t at = 0; at < doomed.size(); ++at) {
        if (const auto* links = w.registry().try_get<hierarchy_component>(doomed[at])) {
            doomed.insert(doomed.end(), links->children.begin(), links->children.end());
        }
    }
    for (auto it = doomed.rbegin(); it != doomed.rend(); ++it) {
        if (w.registry().alive(*it)) {
            w.destroy(*it);
        }
    }
}

}  // namespace

auto world_grid_system::spawn_fixture_(
    vec3i chunk_coord, const ::vw::content::fixture_record& record
) -> entity {
    const auto* spawn = fixture_kinds_.find(record.kind);
    if (spawn == nullptr || !columns_.grid) {
        return invalid_entity;
    }
    const vec3i cell  = (chunk_coord * chunk::size) + record.cell;
    const entity made = (*spawn)(
        *world_,
        {.record                = record,
         .cell                  = cell,
         .world_units_per_voxel = columns_.grid->world_units_per_voxel()}
    );
    if (!world_->registry().alive(made)) {
        return invalid_entity;
    }
    if (!world_->has<stored_fixture_component>(made)) {
        world_->modify(made).with<stored_fixture_component>();
    }
    world_->edit<stored_fixture_component>(made) = {.record = record, .chunk = chunk_coord};
    fixture_codecs_.restore(world_->registry(), made, record.blocks);
    stored_fixtures_[chunk_coord].push_back(made);
    return made;
}

auto world_grid_system::spawn_fixtures_(
    vec3i chunk_coord, std::span<const ::vw::content::fixture_record> records
) -> void {
    constexpr log::log_category lc{"fixtures"};
    for (const auto& record : records) {
        if (spawn_fixture_(chunk_coord, record) == invalid_entity) {
            log::warn(lc, "fixture kind '{}' is not registered, its record is kept", record.kind);
            orphan_fixtures_[chunk_coord].push_back(record);
        }
    }
}

auto world_grid_system::drop_fixtures_(
    vec2i column
) -> void {
    std::vector<entity> doomed;
    std::erase_if(stored_fixtures_, [&](auto& entry) {
        if (entry.first.x != column.x || entry.first.z != column.y) {
            return false;
        }
        doomed.insert(doomed.end(), entry.second.begin(), entry.second.end());
        return true;
    });
    std::erase_if(orphan_fixtures_, [&](const auto& entry) {
        return entry.first.x == column.x && entry.first.z == column.y;
    });
    for (const entity owner : doomed) {
        destroy_fixture_tree(*world_, owner);
    }
}

auto world_grid_system::drop_all_fixtures_() -> void {
    for (const auto& [chunk_coord, owners] : stored_fixtures_) {
        for (const entity owner : owners) {
            destroy_fixture_tree(*world_, owner);
        }
    }
    stored_fixtures_.clear();
    orphan_fixtures_.clear();
}

auto world_grid_system::place_fixture(
    ::vw::content::fixture_record record, vec3i cell
) -> std::expected<entity, world_edit_error> {
    if (!columns_.grid) {
        return std::unexpected(world_edit_error::closed);
    }
    const vec3i chunk_coord =
        columns_.grid->world_to_chunk_coord(cell * columns_.grid->world_units_per_voxel());
    if (!::vw::content::inside_world_height(chunk_coord.y)) {
        return std::unexpected(world_edit_error::outside_world);
    }
    if (!columns_.grid->has_column({chunk_coord.x, chunk_coord.z})) {
        return std::unexpected(world_edit_error::unknown_column);
    }
    if (columns_.grid->ensure_chunk(chunk_coord) == nullptr) {
        return std::unexpected(world_edit_error::missing_terrain);
    }
    if (fixture_kinds_.find(record.kind) == nullptr || record.rotation > 3) {
        return std::unexpected(world_edit_error::invalid_fixture);
    }
    record.cell     = cell - (chunk_coord * chunk::size);
    const auto made = spawn_fixture_(chunk_coord, record);
    if (made == invalid_entity) {
        return std::unexpected(world_edit_error::invalid_fixture);
    }
    return made;
}

auto world_grid_system::remove_fixture(
    entity owner
) -> bool {
    const auto* stored = world_->registry().try_get<stored_fixture_component>(owner);
    if (stored == nullptr) {
        return false;
    }
    if (auto found = stored_fixtures_.find(stored->chunk); found != stored_fixtures_.end()) {
        std::erase(found->second, owner);
    }
    destroy_fixture_tree(*world_, owner);
    return true;
}

auto world_grid_system::stored_fixture_records(
    vec3i chunk_coord
) const -> std::vector<::vw::content::fixture_record> {
    std::vector<::vw::content::fixture_record> records;
    if (const auto found = orphan_fixtures_.find(chunk_coord); found != orphan_fixtures_.end()) {
        records = found->second;
    }
    const auto found = stored_fixtures_.find(chunk_coord);
    if (found == stored_fixtures_.end()) {
        return records;
    }
    const auto& reg = world_->registry();
    for (const entity owner : found->second) {
        if (!reg.alive(owner)) {
            continue;
        }
        const auto* stored = reg.try_get<stored_fixture_component>(owner);
        if (stored == nullptr) {
            continue;
        }
        if (const auto* fixture = reg.try_get<fixture_component>(owner);
            fixture != nullptr && fixture->is_broken()) {
            continue;
        }
        auto record   = stored->record;
        record.blocks = fixture_codecs_.blocks_of(reg, owner, stored->record.blocks);
        records.push_back(std::move(record));
    }
    return records;
}

auto world_grid_system::stored_fixture_count() const -> std::size_t {
    std::size_t count = 0;
    for (const auto& [chunk_coord, owners] : stored_fixtures_) {
        count += owners.size();
    }
    return count;
}

}  // namespace vw::ecs
