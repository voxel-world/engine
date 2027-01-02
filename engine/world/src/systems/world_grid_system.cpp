module vw.world;

import std;
import vw.core;
import vw.world.content;

namespace vw::ecs {

using ::vw::content::tile_coord;
using ::vw::content::tile_of_chunk;

namespace {

auto next_fixture_lifetime() -> uint64 {
    static std::atomic<uint64> next{1};
    return next.fetch_add(1, std::memory_order_relaxed);
}

constexpr uint32 tiles_in_flight = 1;
constexpr uint32 reads_in_flight = 128;
constexpr uint32 reads_per_frame = 128;
constexpr float32 loading_ms     = 1.5F;

constexpr std::array<vec3i, 6> chunk_sides{{
    {1, 0, 0},
    {-1, 0, 0},
    {0, 1, 0},
    {0, -1, 0},
    {0, 0, 1},
    {0, 0, -1},
}};

auto heading_of(
    vec3f velocity
) -> vec2i {
    const float32 speed = std::sqrt((velocity.x * velocity.x) + (velocity.z * velocity.z));
    if (speed < 1.0F) {
        return {};
    }
    const auto step = [&](float32 along) -> int32 {
        const float32 share = along / speed;
        return share > 0.38F ? 1 : (share < -0.38F ? -1 : 0);
    };
    return {step(velocity.x), step(velocity.z)};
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
    , chunks_{std::move(other.chunks_)}
    , viewers_{std::move(other.viewers_)}
    , status_{other.status_}
    , saver_{std::move(other.saver_)}
    , fixture_kinds_{std::move(other.fixture_kinds_)}
    , fixture_codecs_{std::move(other.fixture_codecs_)}
    , stored_fixtures_{std::move(other.stored_fixtures_)}
    , orphan_fixtures_{std::move(other.orphan_fixtures_)}
    , stats_{other.stats_} {
    wire_saver_();
}

auto world_grid_system::operator=(
    world_grid_system&& other
) noexcept -> world_grid_system& {
    if (this != &other) {
        shutdown();
        world_           = other.world_;
        fixture_hosts_   = std::move(other.fixture_hosts_);
        chunks_          = std::move(other.chunks_);
        viewers_         = std::move(other.viewers_);
        status_          = other.status_;
        saver_           = std::move(other.saver_);
        fixture_kinds_   = std::move(other.fixture_kinds_);
        fixture_codecs_  = std::move(other.fixture_codecs_);
        stored_fixtures_ = std::move(other.stored_fixtures_);
        orphan_fixtures_ = std::move(other.orphan_fixtures_);
        stats_           = other.stats_;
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
    std::unique_ptr<checkpoint_writer> saver
) -> void {
    save_all();
    saver_ = std::move(saver);
    wire_saver_();
    if (saver_ && chunks_.grid) {
        chunks_.grid->for_each_chunk([&](vec3i coord, const chunk&) {
            saver_->adopt(*chunks_.grid, coord);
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
    }
}

auto world_grid_system::saver() -> checkpoint_writer* {
    return saver_.get();
}

auto world_grid_system::saver() const -> const checkpoint_writer* {
    return saver_.get();
}

auto world_grid_system::save_all() -> void {
    if (!saver_) {
        return;
    }
    const uint64 failed = saver_->stats().failures;
    if (chunks_.grid) {
        follow_edits_(chunks_);
        saver_->flush_all(*chunks_.grid);
    }
    saver_->wait();
    if (chunks_.grid && saver_->stats().failures != failed) {
        saver_->flush_all(*chunks_.grid);
        saver_->wait();
    }
}

auto world_grid_system::set_grid(
    std::unique_ptr<world_grid> grid
) -> void {
    save_all();
    drop_all_fixtures_();
    ++context_epoch_;
    clear_transient_state_(chunks_);
    chunks_.grid             = std::move(grid);
    chunks_.reseeded         = true;
    chunks_.light_since      = chunks_.grid ? chunks_.grid->occupancy_serial() : 0;
    chunks_.light_edit_since = chunks_.grid ? chunks_.grid->edit_serial() : 0;
}

auto world_grid_system::set_generator(
    std::unique_ptr<generation_queue> generator
) -> void {
    chunks_.reader.reset();
    chunks_.generator = std::move(generator);
    chunks_.tile_plan.clear();
    chunks_.unknown_tiles.clear();
    chunks_.broken_levels.clear();
    chunks_.columns.rewind();
    chunks_.reseeded = true;
    chunks_.light_builder.reset();
    for (auto& [coord, phase] : std::exchange(chunks_.light_phases, {})) {
        chunks_.light_phases.emplace(coord, light_phase::queued);
    }
    chunks_.light_queue.assign_range(chunks_.light_phases | std::views::keys);
    chunks_.light_sorted = false;
    if (chunks_.generator) {
        chunks_.light_builder = std::make_unique<sky_light_builder>(chunks_.generator->executor());
        chunks_.reader        = std::make_unique<column_reader>(
            chunks_.generator->store(),
            chunks_.generator->executor(),
            chunks_.generator->world_units_per_voxel()
        );
    }
}

auto world_grid_system::grid() -> world_grid* {
    return chunks_.grid.get();
}

auto world_grid_system::grid() const -> const world_grid* {
    return chunks_.grid.get();
}

auto world_grid_system::generator() -> generation_queue* {
    return chunks_.generator.get();
}

auto world_grid_system::generator() const -> const generation_queue* {
    return chunks_.generator.get();
}

auto world_grid_system::reader() const -> const column_reader* {
    return chunks_.reader.get();
}

auto world_grid_system::has_grid() const -> bool {
    return chunks_.grid != nullptr;
}

auto world_grid_system::has_generator() const -> bool {
    return chunks_.generator != nullptr;
}

auto world_grid_system::get_generator_stats() const -> generation_stats {
    return chunks_.generator ? chunks_.generator->stats() : generation_stats{};
}

auto world_grid_system::get_reader_stats() const -> column_reader_stats {
    return chunks_.reader ? chunks_.reader->stats() : column_reader_stats{};
}

auto world_grid_system::get_stats() const -> const world_grid_system_stats& {
    return stats_;
}

auto world_grid_system::memory_stats() const -> world_memory_stats {
    world_memory_stats memory;
    memory.staged_chunks = chunks_.staged.size();
    memory.known_tiles   = chunks_.known_tiles.size();
    if (chunks_.grid) {
        memory.resident_chunks = chunks_.grid->chunk_count();
        memory.known_columns   = chunks_.grid->column_count();
        chunks_.grid->for_each_chunk([&](vec3i, const chunk& held) {
            if (const auto& volume = held.get_volume(); volume && volume->light() != nullptr) {
                memory.light_bytes += volume->light()->memory_bytes();
            }
        });
    }
    for (const auto& [coord, data] : chunks_.staged) {
        if (data.volume && data.volume->light() != nullptr) {
            memory.light_bytes += data.volume->light()->memory_bytes();
        }
    }
    if (chunks_.grid) {
        chunks_.grid->for_each_air_sky([&](vec3i, const ::vw::content::light_field& field) {
            memory.light_bytes += sizeof(field) + field.memory_bytes();
        });
        chunks_.grid->for_each_tops([&](vec2i, const ::vw::content::top_map& tops) {
            memory.light_bytes += sizeof(tops);
        });
    }
    if (chunks_.generator) {
        const auto store    = chunks_.generator->store()->stats();
        memory.stored_tiles = store.cached;
        memory.stored_bytes = store.cached_bytes;
    }
    return memory;
}

auto world_grid_system::shutdown() -> void {
    save_all();
    drop_all_fixtures_();
    saver_.reset();
    ++context_epoch_;
    clear_transient_state_(chunks_);
    chunks_.reader.reset();
    chunks_.light_builder.reset();
    chunks_.generator.reset();
    chunks_.grid.reset();
}

auto world_grid_system::request_boundary_refresh(
    std::span<const entity> entities
) -> void {
    boundary_requests_.insert(boundary_requests_.end(), entities.begin(), entities.end());
}

// см. docs/architecture/world.md#резидентность
auto world_grid_system::update(
    float32 dt
) -> void {
    seat_fixtures_();
    auto& reg = world_->registry();
    if (!chunks_.grid || !chunks_.generator) {
        boundary_requests_.clear();
        boundary_next_ = 0;
        return;
    }

    stats_.stage_ms     = 0.0F;
    stats_.integrate_ms = 0.0F;
    stats_.request_ms   = 0.0F;
    stats_.plan_ms      = 0.0F;
    stats_.unload_ms    = 0.0F;

    auto& layer         = chunks_;
    const auto before   = layer.planner;
    const bool moved    = refresh_viewers_();
    const bool reseeded = std::exchange(layer.reseeded, false);
    if (reseeded) {
        layer.entered = false;
    }
    if (moved || reseeded) {
        layer.grid->cells_.residency_changed();
        layer.status_revision = {};
        stats_.plan_ms += measure_ms([&] {
            plan_tiles_(layer);
            layer.columns.plan(layer.planner);
        });
        stats_.unload_ms = measure_ms([&] {
            unload_far_(layer, reseeded ? residency_planner{} : before);
            forget_far_tiles_(layer);
        });
    }

    stats_.request_ms += measure_ms([&] {
        accept_tiles_(layer);
        dispatch_tiles_(layer);
    });
    if (std::exchange(layer.replan, false)) {
        layer.columns.rewind();
    }
    stats_.request_ms += measure_ms([&] { dispatch_reads_(layer); });
    stats_.stage_ms += measure_ms([&] {
        accept_tops_(layer);
        stage_arrivals_(layer);
    });
    stats_.light_ms = measure_ms([&] {
        follow_edits_(layer);
        run_relight_(layer);
        accept_light_(layer);
        find_ready_(layer);
        build_light_(layer);
    });
    stats_.integrate_ms += measure_ms([&] { integrate_ready_(layer); });
    adopt_bared_(layer);
    settle_retired_(layer);
    if (saver_) {
        saver_->step(*layer.grid, world_->resource<frame_budget>(), dt);
    }
    restore_boundaries_();
    stats_.light_ms += measure_ms([&] {
        follow_edits_(layer);
        build_light_(layer);
    });
    update_status_(layer);
    update_grid_stats_();

    for (const entity ent : reg.requested<world_view_component>()) {
        reg.notify_changed<world_view_component>(ent);
    }
    reg.clear_requested<world_view_component>();
}

// см. docs/architecture/world.md#мировая-сетка
auto world_grid_system::seat_fixtures_() -> void {
    if (!chunks_.grid) {
        return;
    }
    world_->registry().for_each<fixture_component>(
        [&](entity ent, const fixture_component& fixture) {
            if (!fixture.is_seated() && !fixture.is_broken() && !fixture.seating_suppressed_) {
                static_cast<void>(chunks_.grid->seat_fixture(ent));
            }
        }
    );
}

auto world_grid_system::refresh_viewers_() -> bool {
    auto& reg = world_->registry();
    std::vector<residency_viewer> viewers;
    reg.for_each<world_view_component, transform_component>(
        [&](entity ent, const world_view_component& view, const transform_component& placed) {
            const auto pos   = placed.get_position();
            const vec3i cell = {
                static_cast<int32>(std::floor(pos.x)),
                static_cast<int32>(std::floor(pos.y)),
                static_cast<int32>(std::floor(pos.z))
            };
            const vec3i chunk_coord = chunks_.grid->world_to_chunk_coord(cell);
            if (auto* own = reg.try_get<viewer_chunk_component>(ent)) {
                own->chunk_coord = chunk_coord;
            } else {
                reg.add(ent, viewer_chunk_component{.chunk_coord = chunk_coord});
            }
            vec2i heading{};
            if (const auto* body = reg.try_get<rigid_body_component>(ent)) {
                heading = heading_of(body->velocity);
            }
            viewers.push_back({.chunk = chunk_coord, .shells = view.shells, .heading = heading});
        }
    );
    viewers_ = viewers;
    return chunks_.planner.set_viewers(viewers);
}

auto world_grid_system::plan_tiles_(
    chunk_layer& layer
) -> void {
    layer.tile_plan = layer.planner.tile_plan();
}

auto world_grid_system::dispatch_tiles_(
    chunk_layer& layer
) -> void {
    auto& generator = *layer.generator;
    const bool reading =
        !layer.columns.is_done() || layer.reader->pending_count() > 0 || !layer.ready.empty();
    for (const planned_tile& entry : layer.tile_plan) {
        if (layer.known_tiles.contains(entry.tile) || layer.unknown_tiles.contains(entry.tile)) {
            continue;
        }
        if (generator.pending_count() >= tiles_in_flight ||
            (entry.priority > tile_priority::visible && reading)) {
            break;
        }
        if (!generator.is_pending(entry.tile)) {
            static_cast<void>(generator.request(entry.tile));
        }
    }
}

auto world_grid_system::accept_tiles_(
    chunk_layer& layer
) -> void {
    while (auto arrival = layer.generator->try_pop()) {
        constexpr int32 side = ::vw::content::tile_chunks;
        const auto touch     = [&] {
            for (int32 index = 0; index < side * side; ++index) {
                layer.touched.insert((arrival->tile * side) + vec2i{index % side, index / side});
            }
        };
        if (!arrival->known) {
            layer.unknown_tiles.insert(arrival->tile);
            touch();
            continue;
        }
        if (!layer.planner.keeps_tile(arrival->tile)) {
            continue;
        }
        layer.grid->set_tile_directory(arrival->tile, arrival->directory);
        layer.known_tiles.insert(arrival->tile);
        layer.replan = true;
        touch();
    }
}

auto world_grid_system::forget_far_tiles_(
    chunk_layer& layer
) -> void {
    std::erase_if(layer.known_tiles, [&](tile_coord tile) {
        if (layer.planner.keeps_tile(tile)) {
            return false;
        }
        layer.grid->forget_tile(tile);
        return true;
    });
    std::erase_if(layer.unknown_tiles, [&](tile_coord tile) {
        return !layer.planner.keeps_tile(tile);
    });
}

auto world_grid_system::unplaced_levels_(
    const chunk_layer& layer, vec2i column
) const -> ::vw::content::level_set {
    using ::vw::content::level_set;
    const auto& grid   = *layer.grid;
    const auto* record = grid.column_record_of(column);
    if (record == nullptr) {
        return ::vw::content::inside_world_columns(column) ? ~level_set{} : level_set{};
    }
    level_set placed;
    for (const int32 level : grid.column_levels(column)) {
        placed.set(level);
    }
    return record->data() & ~placed & ~broken_levels_(layer, column);
}

auto world_grid_system::broken_levels_(
    const chunk_layer& layer, vec2i column
) const -> ::vw::content::level_set {
    const auto found = layer.broken_levels.find(column);
    return found != layer.broken_levels.end() ? found->second : ::vw::content::level_set{};
}

auto world_grid_system::is_unreadable_(
    const chunk_layer& layer, vec3i coord
) const -> bool {
    return layer.unknown_tiles.contains(::vw::content::tile_of_chunk(coord)) ||
        broken_levels_(layer, {coord.x, coord.z}).has(coord.y);
}

auto world_grid_system::wanted_read_(
    chunk_layer& layer, vec2i column
) -> column_request {
    column_request wanted{.column = column};
    const auto* record = layer.grid->column_record_of(column);
    if (!::vw::content::inside_world_columns(column) || record == nullptr) {
        return wanted;
    }
    if (layer.grid->tops_of(column) == nullptr) {
        if (record->data().any()) {
            wanted.tops = true;
        } else {
            ::vw::content::top_map tops;
            record->stone().for_each([&](int32 level) { tops.cover_all(level); });
            layer.grid->set_tops(column, std::make_shared<::vw::content::top_map>(tops));
            layer.touched.insert(column);
        }
    }
    wanted.levels = layer.planner.wanted_levels(column) & unplaced_levels_(layer, column);
    if (const auto staged = layer.staged_levels.find(column); staged != layer.staged_levels.end()) {
        wanted.levels = wanted.levels & ~staged->second;
    }
    return wanted;
}

auto world_grid_system::dispatch_reads_(
    chunk_layer& layer
) -> void {
    layer.columns.begin_frame();
    uint32 sent = 0;
    while (sent < reads_per_frame && layer.reader->pending_count() < reads_in_flight) {
        const auto column = layer.columns.next();
        if (!column) {
            break;
        }
        const auto wanted = wanted_read_(layer, *column);
        if (wanted.tops || wanted.levels.any()) {
            sent += layer.reader->request(wanted);
        }
    }
}

auto world_grid_system::stage_arrivals_(
    chunk_layer& layer
) -> void {
    const float32 own_ms = status_.loading ? loading_ms : 0.25F;
    constexpr log::log_category lc{"residency"};
    budget_slice slice{world_->resource<frame_budget>(), own_ms};
    auto& store = world_->system<model_system>().store();
    while (!slice.exhausted()) {
        auto arrival = layer.reader->try_pop();
        if (!arrival) {
            break;
        }
        slice.done_one();
        const vec3i coord = arrival->coord;
        if (arrival->failed) {
            log::warn(lc, "chunk {} {} {} could not be read", coord.x, coord.y, coord.z);
            layer.broken_levels[{coord.x, coord.z}].set(coord.y);
            layer.touched.insert({coord.x, coord.z});
            layer.status_revision = {};
            continue;
        }
        if (!arrival->chunk) {
            if (layer.grid->forget_record(coord)) {
                layer.touched.insert({coord.x, coord.z});
            }
            continue;
        }
        if (!layer.planner.is_kept(coord) || layer.grid->has_chunk(coord) ||
            !layer.grid->has_column({coord.x, coord.z})) {
            continue;
        }
        auto published = std::move(*arrival->chunk).publish(store);
        if (!published) {
            std::terminate();
        }
        stage_(layer, coord, std::move(*published));
        for (const vec3i side : chunk_sides) {
            if (layer.grid->has_chunk(coord + side)) {
                static_cast<void>(refresh_boundary_(layer, coord + side));
            }
        }
    }
}

auto world_grid_system::model_at_(
    const chunk_layer& layer, vec3i chunk_coord
) const -> ::vw::content::model_view {
    if (const auto* placed = layer.grid->find_chunk(chunk_coord)) {
        return placed->get_volume()->stationary_voxels();
    }
    const auto it = layer.staged.find(chunk_coord);
    return it != layer.staged.end() ?
        it->second.volume->read_voxels() :
        ::vw::content::model_view{};
}

auto world_grid_system::fill_face_(
    chunk_layer& layer,
    ::vw::content::chunk_volume& vol,
    vec3i chunk_coord,
    spatial::cube::face face
) -> bool {
    const auto at = chunk_coord + spatial::cube::normal_offset(face);
    if (auto neighbor = model_at_(layer, at); neighbor.valid()) {
        vol.set_boundary_slice(
            face,
            neighbor,
            world_->catalog().materials.swaying(),
            world_->catalog().materials.simulated()
        );
        return true;
    }
    if (layer.grid->chunk_kind(at) == world_chunk_kind::air) {
        vol.set_boundary_air(face);
        return true;
    }
    if (layer.grid->chunk_kind(at) == world_chunk_kind::stone) {
        vol.set_boundary_stone(face);
        return true;
    }
    return false;
}

auto world_grid_system::refresh_boundary_(
    chunk_layer& layer, vec3i chunk_coord
) -> bool {
    auto* placed = layer.grid->get_chunk(chunk_coord);
    if (placed == nullptr) {
        return false;
    }
    auto& vol   = *placed->get_volume();
    bool filled = false;
    for (const spatial::cube::face face : spatial::cube::faces) {
        if (!vol.has_boundary_slice(face) && fill_face_(layer, vol, chunk_coord, face)) {
            filled = true;
            placed->set_known_neighbors(
                static_cast<uint8>(placed->known_neighbors() | spatial::cube::face_mask(face))
            );
            layer.grid->bare_stone_around(chunk_coord, spatial::cube::face_mask(face));
        }
    }
    return filled;
}

auto world_grid_system::restore_boundaries_() -> void {
    if (chunks_.grid == nullptr) {
        return;
    }
    auto& reg                       = world_->registry();
    stats_.boundary_restored        = 0;
    static constexpr float32 own_ms = 0.1F;
    budget_slice slice{world_->resource<frame_budget>(), own_ms};
    for (; boundary_next_ < boundary_requests_.size() && !slice.exhausted(); ++boundary_next_) {
        const entity ent = boundary_requests_[boundary_next_];
        if (!reg.has<transform_component>(ent)) {
            continue;
        }
        const auto at = reg.get<transform_component>(ent).get_position();
        const auto cc = chunks_.grid->world_to_chunk_coord(
            vec3i{static_cast<int32>(at.x), static_cast<int32>(at.y), static_cast<int32>(at.z)}
        );
        auto* placed = chunks_.grid->get_chunk(cc);
        if (placed == nullptr || placed->get_entity() != ent) {
            continue;
        }
        if (refresh_boundary_(chunks_, cc)) {
            ++stats_.boundary_restored;
            slice.done_one();
        }
    }
    if (boundary_next_ == boundary_requests_.size()) {
        boundary_requests_.clear();
        boundary_next_ = 0;
    }
}

// см. docs/architecture/world.md#резидентность
auto world_grid_system::integrate_ready_(
    chunk_layer& layer
) -> void {
    const float32 own_ms = status_.loading ? loading_ms : 0.25F;
    budget_slice slice{world_->resource<frame_budget>(), own_ms};
    float32 faces_total  = 0.0F;
    float32 create_total = 0.0F;
    if (!std::exchange(layer.ready_sorted, true)) {
        std::ranges::sort(layer.ready, [&](vec3i a, vec3i b) {
            return layer.planner.distance_sq(a) > layer.planner.distance_sq(b);
        });
    }
    while (!layer.ready.empty() && !slice.exhausted()) {
        const vec3i coord = layer.ready.back();
        layer.ready.pop_back();
        layer.queued.erase(coord);
        const auto it = layer.staged.find(coord);
        if (it == layer.staged.end() || !layer.planner.is_visible(coord) ||
            !it->second.volume->is_lit()) {
            continue;
        }
        chunk_data data = std::move(it->second);
        layer.staged.erase(it);
        note_unstaged_(layer, coord);
        faces_total += measure_ms([&] {
            for (const spatial::cube::face face : spatial::cube::faces) {
                static_cast<void>(fill_face_(layer, *data.volume, coord, face));
            }
        });
        create_total += measure_ms([&] {
            auto* placed =
                layer.grid->place_chunk(coord, std::move(data.volume), std::move(data.owner));
            placed->metadata_ = std::move(data.metadata);
            static_cast<void>(layer.grid->take_air_sky(coord));
            layer.grid->bare_stone_around(coord, spatial::cube::all_faces_mask);
            for (const vec3i side : chunk_sides) {
                const auto* beside = layer.grid->find_chunk(coord + side);
                if (beside != nullptr && beside->is_bared_stone()) {
                    static_cast<void>(refresh_boundary_(layer, coord + side));
                }
            }
        });
        layer.arrivals.push_back(coord);
        if (!data.fixtures.empty()) {
            spawn_fixtures_(coord, data.fixtures);
        }
        if (saver_) {
            saver_->adopt(*layer.grid, coord);
        }
        layer.grid->restore_cells_(coord);
        slice.done_one();
    }
    stats_.boundary_from_ms = faces_total;
    stats_.chunk_create_ms  = create_total;
}

auto world_grid_system::adopt_bared_(
    chunk_layer& layer
) -> void {
    for (const vec3i coord : layer.grid->take_bared()) {
        const auto* held = layer.grid->find_chunk(coord);
        if (held == nullptr) {
            continue;
        }
        static_cast<void>(refresh_boundary_(layer, coord));
        if (saver_ && held->is_bared_stone()) {
            saver_->adopt(*layer.grid, coord);
        }
    }
}

auto world_grid_system::unload_chunk_(
    chunk_layer& layer, vec3i coord
) -> void {
    if (saver_) {
        saver_->flush_chunk(*layer.grid, coord);
    }
    drop_fixtures_(coord);
    std::optional<int32> shadow_floor;
    if (const auto* placed = layer.grid->find_chunk(coord)) {
        const vec2i column{coord.x, coord.z};
        if (placed->get_volume()->stationary_snapshot() && layer.planner.keeps_column(column)) {
            if (const auto tops = layer.grid->tops_of(column)) {
                shadow_floor = tops->low();
            }
        }
        layer.retired_volumes.push_back(placed->get_volume());
    }
    if (auto retired = layer.grid->unload_chunk(coord)) {
        const entity owner = retired->get_entity();
        if (world_->registry().has<model_component>(owner)) {
            world_->edit<model_component>(owner).visible = false;
        }
        layer.retired_chunks.push_back(std::move(retired));
        if (shadow_floor) {
            const auto corner = coord * chunk::size;
            const auto high   = corner + vec3i{chunk::size - 1};
            if (*shadow_floor < high.y) {
                relight_(layer, {corner.x, *shadow_floor, corner.z}, high);
            }
        }
    }
    layer.light_blind.erase(coord);
}

auto world_grid_system::unload_far_(
    chunk_layer& layer, const residency_planner& before
) -> void {
    std::vector<vec3i> leaving;
    const auto holds_a_wall = [&](vec3i coord, const chunk& held) {
        return held.is_bared_stone() && std::ranges::any_of(chunk_sides, [&](vec3i side) {
                   const auto* beside = layer.grid->find_chunk(coord + side);
                   return beside != nullptr && !beside->is_bared_stone() &&
                       layer.planner.is_kept(coord + side);
               });
    };
    layer.grid->for_each_chunk([&](vec3i coord, const chunk& held) {
        if (!layer.planner.is_kept(coord) && !holds_a_wall(coord, held)) {
            leaving.push_back(coord);
        }
    });
    if (!leaving.empty()) {
        follow_edits_(layer);
    }
    for (const vec3i coord : leaving) {
        unload_chunk_(layer, coord);
    }
    for (auto it = layer.staged.begin(); it != layer.staged.end();) {
        if (layer.planner.is_kept(it->first)) {
            ++it;
            continue;
        }
        const vec3i gone = it->first;
        layer.retired_staged.push_back(std::move(it->second));
        it = layer.staged.erase(it);
        note_unstaged_(layer, gone);
    }
    std::vector<vec3i> dark_air;
    layer.grid->for_each_air_sky([&](vec3i coord, const ::vw::content::light_field&) {
        if (!layer.planner.is_kept(coord)) {
            dark_air.push_back(coord);
        }
    });
    for (const vec3i coord : dark_air) {
        static_cast<void>(layer.grid->take_air_sky(coord));
    }
    std::vector<vec2i> bare_columns;
    layer.grid->for_each_tops([&](vec2i column, const ::vw::content::top_map&) {
        if (!layer.planner.keeps_column(column) && layer.grid->column_levels(column).empty()) {
            bare_columns.push_back(column);
        }
    });
    for (const vec2i column : bare_columns) {
        layer.grid->drop_tops(column);
    }
    std::erase_if(layer.light_blind, [&](vec3i coord) { return !layer.planner.is_kept(coord); });
    std::erase_if(layer.broken_levels, [&](const auto& entry) {
        return !layer.planner.keeps_column(entry.first);
    });
    layer.ready_sorted = false;
    layer.light_sorted = false;
    layer.planner.for_each_visible_column([&](vec2i column) {
        if (layer.planner.visible_levels(column) != before.visible_levels(column)) {
            layer.touched.insert(column);
        }
    });
    layer.status_revision = {};
}

auto world_grid_system::settle_retired_(
    chunk_layer& layer
) -> void {
    static constexpr float32 own_ms      = 0.1F;
    static constexpr float32 backlog_ms  = 1.0F;
    static constexpr std::size_t backlog = 256;
    const std::size_t queued = layer.retired_chunks.size() + layer.retired_staged.size();
    budget_slice slice{world_->resource<frame_budget>(), queued > backlog ? backlog_ms : own_ms};
    while (!slice.exhausted()) {
        if (!layer.retired_chunks.empty()) {
            layer.retired_chunks.pop_back();
        } else if (!layer.retired_staged.empty()) {
            layer.retired_staged.pop_back();
        } else if (!layer.retired_volumes.empty()) {
            layer.retired_volumes.pop_back();
        } else {
            break;
        }
        slice.done_one();
    }
}

auto world_grid_system::update_status_(
    chunk_layer& layer
) -> void {
    const std::array<uint64, 4> revision{
        layer.grid->topology_revision(),
        layer.known_tiles.size(),
        layer.unknown_tiles.size(),
        layer.ready.size()
    };
    if (revision == layer.status_revision) {
        status_.tiles_pending = layer.generator->pending_count();
        return;
    }
    layer.status_revision = revision;
    residency_status status;
    status.has_viewers   = !layer.planner.viewers().empty();
    status.tiles_pending = layer.generator->pending_count();
    bool guarded         = true;
    layer.planner.for_each_guarded([&](vec3i coord) {
        const bool near    = layer.planner.is_near(coord);
        const bool missing = !layer.grid->has_chunk(coord) &&
            layer.grid->chunk_kind(coord) == world_chunk_kind::unknown;
        status.near_total += near ? 1U : 0U;
        status.near_missing += near && missing ? 1U : 0U;
        guarded = guarded && (!missing || is_unreadable_(layer, coord));
    });
    bool tiles_known = true;
    layer.planner.for_each_visible_column([&](vec2i column) {
        const auto tile = ::vw::content::tile_of_column(column);
        if (!::vw::content::inside_world_columns(column) || layer.unknown_tiles.contains(tile)) {
            return;
        }
        const auto visible = layer.planner.visible_levels(column);
        tiles_known        = tiles_known && layer.known_tiles.contains(tile);
        status.visible_total += static_cast<uint32>(visible.count());
        status.visible_missing +=
            static_cast<uint32>((visible & unplaced_levels_(layer, column)).count());
    });
    status.near_ready    = status.has_viewers && status.near_missing == 0;
    status.visible_ready = status.has_viewers && status.visible_missing == 0;
    layer.entered        = status.has_viewers && (layer.entered || status.visible_ready);
    layer.settled        = tiles_known && status.visible_missing == 0 && layer.ready.empty();
    status.loading       = status.has_viewers && (!guarded || !layer.entered);
    status_              = status;
}

auto world_grid_system::update_grid_stats_() -> void {
    stats_.pending_count = chunks_.reader->pending_count() + chunks_.columns.left() +
        chunks_.generator->pending_count();
    stats_.loaded_count  = chunks_.grid->chunk_count();
    stats_.drawn_count   = chunks_.grid->drawn_chunk_count();
    stats_.staged_count  = static_cast<uint32>(chunks_.staged.size());
    stats_.ready_count   = static_cast<uint32>(chunks_.ready.size());
    stats_.tiles_known   = static_cast<uint32>(chunks_.known_tiles.size());
    stats_.tiles_pending = chunks_.generator->pending_count();
    stats_.reads_pending = chunks_.reader->pending_count();
    stats_.light_backlog =
        static_cast<uint32>(chunks_.light_phases.size()) + chunks_.relight.backlog();
    stats_.light_waiting = static_cast<uint32>(chunks_.light_blind.size());
}

auto world_grid_system::streaming_settled() const -> bool {
    return chunks_.grid && chunks_.generator && chunks_.reader && chunks_.settled &&
        chunks_.ready.empty() && !chunks_.replan &&
        chunks_.status_revision != std::array<uint64, 4>{};
}

auto world_grid_system::clear_transient_state_(
    chunk_layer& layer
) -> void {
    layer.tile_plan.clear();
    layer.known_tiles.clear();
    layer.unknown_tiles.clear();
    layer.columns.clear();
    layer.staged.clear();
    layer.ready.clear();
    layer.queued.clear();
    layer.arrivals.clear();
    layer.staged_levels.clear();
    layer.broken_levels.clear();
    layer.touched.clear();
    layer.light_queue.clear();
    layer.light_phases.clear();
    layer.light_blind.clear();
    layer.light_held.clear();
    layer.relight.clear();
    if (layer.light_builder) {
        layer.light_builder->wait_idle();
        while (layer.light_builder->try_pop()) {}
    }
    layer.retired_chunks.clear();
    layer.retired_staged.clear();
    layer.retired_volumes.clear();
    layer.planner         = {};
    layer.status_revision = {};
    layer.settled         = false;
    layer.entered         = false;
    viewers_.clear();
    status_ = {};
}

auto world_grid_system::get_light_stats() const -> sky_light_stats {
    return chunks_.light_builder ? chunks_.light_builder->stats() : sky_light_stats{};
}

auto world_grid_system::light_settled() const -> bool {
    const auto& layer = chunks_;
    return layer.light_phases.empty() && layer.relight.backlog() == 0 && layer.touched.empty() &&
        layer.columns.is_done() && (!layer.reader || layer.reader->pending_count() == 0);
}

auto world_grid_system::stage_(
    chunk_layer& layer, vec3i coord, chunk_data data
) -> void {
    const vec2i column{coord.x, coord.z};
    layer.staged.insert_or_assign(coord, std::move(data));
    layer.staged_levels[column].set(coord.y);
    layer.touched.insert(column);
    const auto tops = layer.grid->tops_of(column);
    if (tops && tops->unresolved().has(coord.y)) {
        const auto moved = settle_tops_(layer, coord);
        if (moved.any()) {
            const vec3i low = coord * chunk::size;
            relight_(
                layer,
                {low.x, moved.low, low.z},
                {low.x + chunk::size - 1, moved.high, low.z + chunk::size - 1}
            );
        }
    }
}

auto world_grid_system::note_unstaged_(
    chunk_layer& layer, vec3i coord
) -> void {
    const auto found = layer.staged_levels.find({coord.x, coord.z});
    if (found == layer.staged_levels.end()) {
        return;
    }
    found->second.clear(coord.y);
    if (!found->second.any()) {
        layer.staged_levels.erase(found);
    }
}

auto world_grid_system::accept_tops_(
    chunk_layer& layer
) -> void {
    while (auto arrival = layer.reader->try_pop_tops()) {
        const vec2i column = arrival->column;
        const auto* record = layer.grid->column_record_of(column);
        if (record == nullptr || !layer.planner.keeps_column(column) ||
            layer.grid->tops_of(column) != nullptr) {
            continue;
        }
        if (!arrival->tops) {
            auto covered = std::make_shared<::vw::content::top_map>();
            (record->data() | record->stone()).for_each([&](int32 level) {
                covered->cover_all(level);
            });
            record->data().for_each([&](int32 level) { covered->set_unresolved(level); });
            arrival->tops = std::move(covered);
        }
        layer.grid->set_tops(column, std::move(arrival->tops));
        ::vw::content::level_set read;
        for (const int32 level : layer.grid->column_levels(column)) {
            read.set(level);
        }
        if (const auto staged = layer.staged_levels.find(column);
            staged != layer.staged_levels.end()) {
            read = read | staged->second;
        }
        read.for_each([&](int32 level) {
            static_cast<void>(settle_tops_(layer, {column.x, level, column.y}));
        });
        layer.touched.insert(column);
    }
}

auto world_grid_system::queue_place_(
    chunk_layer& layer, vec3i coord
) -> void {
    if (layer.queued.insert(coord).second) {
        layer.ready.push_back(coord);
        layer.ready_sorted = false;
    }
}

auto world_grid_system::queue_light_(
    chunk_layer& layer, vec3i coord
) -> void {
    const auto [found, fresh] = layer.light_phases.try_emplace(coord, light_phase::queued);
    if (fresh) {
        layer.light_queue.push_back(coord);
        layer.light_sorted = false;
    } else if (found->second == light_phase::building) {
        found->second = light_phase::stale;
    }
}

// см. docs/architecture/world.md#свет-мира
auto world_grid_system::find_ready_(
    chunk_layer& layer
) -> void {
    using ::vw::content::level_set;
    if (layer.touched.empty()) {
        return;
    }
    struct missing_levels {
        level_set all;
        level_set awaited;
    };
    const auto& grid = *layer.grid;
    std::unordered_map<vec2i, missing_levels> known;
    const auto missing_in = [&](vec2i column) -> const missing_levels& {
        const auto [found, fresh] = known.try_emplace(column);
        auto& missing             = found->second;
        if (!fresh || !::vw::content::inside_world_columns(column)) {
            return missing;
        }
        const auto* record = grid.column_record_of(column);
        if (record == nullptr) {
            const auto tile = ::vw::content::tile_of_column(column);
            missing.all     = ~level_set{};
            if (!layer.unknown_tiles.contains(tile)) {
                missing.awaited = layer.known_tiles.contains(tile) ?
                    missing.all :
                    layer.planner.visible_levels(column);
            }
            return missing;
        }
        if (grid.tops_of(column) == nullptr) {
            missing.all     = ~level_set{};
            missing.awaited = missing.all;
            return missing;
        }
        level_set held;
        for (const int32 level : grid.column_levels(column)) {
            held.set(level);
        }
        if (const auto staged = layer.staged_levels.find(column);
            staged != layer.staged_levels.end()) {
            held = held | staged->second;
        }
        missing.all     = record->data() & ~held;
        missing.awaited = missing.all & ~broken_levels_(layer, column);
        return missing;
    };
    const auto spread = [](const level_set& levels) {
        return levels | levels.raised() | levels.lowered();
    };

    std::unordered_set<vec2i> around;
    for (const vec2i column : std::exchange(layer.touched, {})) {
        for (int32 dz = -1; dz <= 1; ++dz) {
            for (int32 dx = -1; dx <= 1; ++dx) {
                around.insert(column + vec2i{dx, dz});
            }
        }
    }
    for (const vec2i column : around) {
        const auto visible = layer.planner.visible_levels(column);
        const auto* record = grid.column_record_of(column);
        const auto tops    = grid.tops_of(column);
        if (!visible.any() || record == nullptr || !tops) {
            continue;
        }
        level_set missing;
        level_set awaited;
        for (int32 dz = -1; dz <= 1; ++dz) {
            for (int32 dx = -1; dx <= 1; ++dx) {
                const auto& near = missing_in(column + vec2i{dx, dz});
                missing          = missing | near.all;
                awaited          = awaited | near.awaited;
            }
        }
        const auto whole = ~spread(missing);
        (visible & ~spread(awaited)).for_each([&](int32 level) {
            const vec3i coord{column.x, level, column.y};
            if (whole.has(level) && layer.light_blind.erase(coord) > 0) {
                queue_light_(layer, coord);
            }
            if (const auto staged = layer.staged.find(coord); staged != layer.staged.end()) {
                if (staged->second.volume->is_lit()) {
                    queue_place_(layer, coord);
                } else {
                    queue_light_(layer, coord);
                }
                return;
            }
            if (grid.has_chunk(coord) || record->stone().has(level) ||
                level * chunk::size > tops->high() || grid.sky_of(coord) != nullptr) {
                return;
            }
            queue_light_(layer, coord);
        });
    }
}

auto world_grid_system::build_light_(
    chunk_layer& layer
) -> void {
    static constexpr uint32 lights_in_flight = 64;
    if (layer.light_queue.empty() || !layer.light_builder) {
        return;
    }
    const float32 own_ms = status_.loading ? loading_ms : 0.25F;
    budget_slice slice{world_->resource<frame_budget>(), own_ms};
    if (!std::exchange(layer.light_sorted, true)) {
        std::ranges::sort(layer.light_queue, [&](vec3i a, vec3i b) {
            return layer.planner.distance_sq(a) > layer.planner.distance_sq(b);
        });
    }
    const auto& grid = *layer.grid;
    while (!layer.light_queue.empty() && !slice.exhausted() &&
           layer.light_builder->pending_count() < lights_in_flight) {
        const vec3i coord = layer.light_queue.back();
        layer.light_queue.pop_back();
        const bool held = grid.has_chunk(coord) || layer.staged.contains(coord);
        if (!layer.planner.is_kept(coord) ||
            (!held && grid.chunk_kind(coord) != world_chunk_kind::air)) {
            layer.light_phases.erase(coord);
            continue;
        }
        slice.done_one();

        sky_light_input input{.chunk = coord};
        std::vector<::vw::content::model_snapshot> snapshots;
        bool blind = false;
        for (int32 dz = -1; dz <= 1; ++dz) {
            for (int32 dx = -1; dx <= 1; ++dx) {
                const vec2i column{coord.x + dx, coord.z + dz};
                auto& tops = input.tops[sky_light_input::column_index({dx, dz})];
                tops       = ::vw::content::inside_world_columns(column) ?
                          grid.tops_of(column) :
                          open_tops();
                if (!tops) {
                    tops  = shut_tops();
                    blind = true;
                }
            }
        }
        if (blind && !layer.planner.is_visible(coord)) {
            layer.light_phases.erase(coord);
            layer.light_blind.insert(coord);
            continue;
        }
        if (const auto level = uniform_sky(input.tops, coord.y)) {
            if (blind) {
                layer.light_blind.insert(coord);
            }
            layer.light_phases.erase(coord);
            apply_light_(layer, coord, ::vw::content::light_field{*level});
            continue;
        }
        for (int32 dy = -1; dy <= 1; ++dy) {
            for (int32 dz = -1; dz <= 1; ++dz) {
                for (int32 dx = -1; dx <= 1; ++dx) {
                    const vec3i step{dx, dy, dz};
                    const vec3i near = coord + step;
                    auto& source     = input.around[sky_light_input::chunk_index(step)];
                    const ::vw::content::chunk_volume* volume = nullptr;
                    if (const auto* placed = grid.find_chunk(near)) {
                        volume = placed->get_volume().get();
                    } else if (const auto staged = layer.staged.find(near);
                               staged != layer.staged.end()) {
                        volume = staged->second.volume.get();
                    }
                    if (volume == nullptr) {
                        const auto kind = grid.chunk_kind(near);
                        source.solid =
                            kind == world_chunk_kind::stone || kind == world_chunk_kind::unknown;
                        blind = blind || kind == world_chunk_kind::unknown;
                        continue;
                    }
                    if (volume->stationary_snapshot()) {
                        source.stationary = volume->stationary_snapshot();
                        source.voxels     = source.stationary->read();
                        continue;
                    }
                    auto snapshot = volume->retained_voxels().valid() ?
                        volume->retained_voxels().retain() :
                        volume->voxel_resource().snapshot();
                    if (!snapshot) {
                        source.solid = true;
                        blind        = true;
                        continue;
                    }
                    source.voxels = snapshot->read();
                    snapshots.push_back(std::move(*snapshot));
                }
            }
        }
        if (blind) {
            layer.light_blind.insert(coord);
            if (!layer.planner.is_visible(coord)) {
                layer.light_phases.erase(coord);
                continue;
            }
        }
        layer.light_phases[coord] = light_phase::building;
        if (!layer.light_builder->request(std::move(input), std::move(snapshots))) {
            layer.light_phases.erase(coord);
        }
    }
}

auto world_grid_system::accept_light_(
    chunk_layer& layer
) -> void {
    stats_.light_built = 0;
    if (!layer.light_builder) {
        return;
    }
    if (layer.relight.backlog() == 0) {
        for (auto& [coord, field] : std::exchange(layer.light_held, {})) {
            const auto phase = layer.light_phases.find(coord);
            const bool again =
                phase != layer.light_phases.end() && phase->second == light_phase::stale;
            layer.light_phases.erase(coord);
            if (again) {
                queue_light_(layer, coord);
            }
            apply_light_(layer, coord, std::move(field));
        }
    }
    while (auto arrival = layer.light_builder->try_pop()) {
        ++stats_.light_built;
        const auto phase = layer.light_phases.find(arrival->chunk);
        const bool again = phase != layer.light_phases.end() && phase->second == light_phase::stale;
        if (phase != layer.light_phases.end()) {
            layer.light_phases.erase(phase);
        }
        if (again) {
            queue_light_(layer, arrival->chunk);
        }
        apply_light_(layer, arrival->chunk, std::move(arrival->field));
    }
}

auto world_grid_system::apply_light_(
    chunk_layer& layer, vec3i coord, ::vw::content::light_field field
) -> void {
    if (layer.relight.backlog() > 0) {
        const auto staged = layer.staged.find(coord);
        if (layer.grid->sky_of(coord) != nullptr ||
            (staged != layer.staged.end() && staged->second.volume->is_lit())) {
            if (layer.light_phases.try_emplace(coord, light_phase::building).second) {
                layer.light_held.insert_or_assign(coord, std::move(field));
            }
            return;
        }
    }
    const auto renew = [&](::vw::content::chunk_volume& volume) {
        if (!volume.is_lit() || !(*volume.light() == field)) {
            volume.set_light(std::move(field));
        }
    };
    if (auto* placed = layer.grid->get_chunk(coord)) {
        renew(*placed->get_volume());
        return;
    }
    if (const auto staged = layer.staged.find(coord); staged != layer.staged.end()) {
        renew(*staged->second.volume);
        if (layer.planner.is_visible(coord)) {
            queue_place_(layer, coord);
        }
        return;
    }
    if (layer.planner.is_kept(coord) && layer.grid->chunk_kind(coord) == world_chunk_kind::air) {
        const auto* held = layer.grid->sky_of(coord);
        if (held == nullptr || !(*held == field)) {
            layer.grid->set_air_sky(coord, std::move(field));
        }
    }
}

auto world_grid_system::relight_(
    chunk_layer& layer, vec3i low, vec3i high
) -> void {
    constexpr int32 reach = sky_reach - 1;
    const auto chunk_at   = [](int32 cell) { return cell >> 6; };
    const int32 bottom    = std::max(chunk_at(low.y - reach), ::vw::content::world_chunk_min_y);
    const int32 top       = std::min(chunk_at(high.y + reach), ::vw::content::world_chunk_max_y);
    for (int32 z = chunk_at(low.z - reach); z <= chunk_at(high.z + reach); ++z) {
        for (int32 x = chunk_at(low.x - reach); x <= chunk_at(high.x + reach); ++x) {
            const auto tops = layer.grid->tops_of({x, z});
            for (int32 y = bottom; y <= top; ++y) {
                const vec3i coord{x, y, z};
                const auto staged = layer.staged.find(coord);
                const bool lit    = layer.grid->sky_of(coord) != nullptr ||
                    (staged != layer.staged.end() && staged->second.volume->is_lit()) ||
                    layer.light_phases.contains(coord);
                const bool shaded = layer.planner.is_visible(coord) && tops &&
                    y * chunk::size <= tops->high() &&
                    layer.grid->chunk_kind(coord) == world_chunk_kind::air;
                if (lit || shaded) {
                    queue_light_(layer, coord);
                }
            }
        }
    }
}

auto world_grid_system::spread_edit_(
    chunk_layer& layer, vec3i low, vec3i high, int32 before_high
) -> bool {
    auto& grid = *layer.grid;
    const vec3i from{(low.x - sky_reach) >> 6, (low.y - sky_reach) >> 6, (low.z - sky_reach) >> 6};
    const vec3i to{(high.x + sky_reach) >> 6, (high.y + sky_reach) >> 6, (high.z + sky_reach) >> 6};
    const vec2i edited{low.x >> 6, low.z >> 6};
    std::vector<vec3i> opened;
    for (int32 z = from.z; z <= to.z; ++z) {
        for (int32 x = from.x; x <= to.x; ++x) {
            const vec2i column{x, z};
            const auto tops = grid.tops_of(column);
            if (!tops || !::vw::content::inside_world_columns(column)) {
                return false;
            }
            const int32 was = column == edited ? before_high : tops->high();
            for (int32 y = from.y; y <= to.y; ++y) {
                const vec3i coord{x, y, z};
                if (!::vw::content::inside_world_height(y)) {
                    continue;
                }
                if (layer.light_phases.contains(coord) || layer.light_blind.contains(coord)) {
                    return false;
                }
                if (grid.sky_of(coord) != nullptr) {
                    continue;
                }
                if (const auto staged = layer.staged.find(coord); staged != layer.staged.end()) {
                    if (!staged->second.volume->is_lit()) {
                        return false;
                    }
                    continue;
                }
                const auto kind = grid.chunk_kind(coord);
                if (kind == world_chunk_kind::stone) {
                    continue;
                }
                if (kind != world_chunk_kind::air || was >= y * chunk::size) {
                    return false;
                }
                if (tops->high() >= y * chunk::size) {
                    opened.push_back(coord);
                }
            }
        }
    }
    for (const vec3i coord : opened) {
        grid.set_air_sky(coord, ::vw::content::light_field{::vw::content::light_field::max_level});
    }
    return true;
}

auto world_grid_system::run_relight_(
    chunk_layer& layer
) -> void {
    stats_.light_relit = 0;
    if (layer.relight.backlog() == 0) {
        return;
    }
    const auto find = [&](vec3i coord) -> std::optional<relight_place> {
        auto& grid = *layer.grid;
        relight_place place{.tops = grid.tops_of({coord.x, coord.z})};
        ::vw::content::chunk_volume* volume = nullptr;
        if (auto* placed = grid.get_chunk(coord)) {
            volume = placed->get_volume().get();
        } else if (const auto staged = layer.staged.find(coord); staged != layer.staged.end()) {
            volume = staged->second.volume.get();
        } else {
            const auto kind = grid.chunk_kind(coord);
            place.solid     = kind == world_chunk_kind::stone;
            place.field     = grid.edit_air_sky(coord);
            const bool open = place.tops && place.tops->high() < coord.y * chunk::size;
            const bool lit  = kind == world_chunk_kind::air && (place.field != nullptr || open);
            return place.solid || lit ? std::optional{std::move(place)} : std::nullopt;
        }
        if (volume == nullptr || !volume->is_lit() || !place.tops) {
            return std::nullopt;
        }
        place.voxels = volume->stationary_voxels();
        place.field  = volume->light();
        return place;
    };
    stats_.light_relit = layer.relight.run(find, light_settings_);
}

auto world_grid_system::find_top_(
    const chunk_layer& layer, vec3i from
) const -> std::pair<int32, bool> {
    int32 y = from.y;
    while (y >= ::vw::content::world_chunk_min_y * chunk::size) {
        const vec3i coord{from.x >> 6, y >> 6, from.z >> 6};
        const int32 floor = coord.y * chunk::size;
        if (const auto voxels = model_at_(layer, coord); voxels.valid()) {
            const auto x     = (from.x >> 3) & 7;
            const auto z     = (from.z >> 3) & 7;
            const auto first = ::vw::content::voxel_page_local_index(from.x & 7, 0, from.z & 7);
            while (y >= floor) {
                const auto colors = voxels.page_at({x, (y >> 3) & 7, z}).colors;
                const auto bottom = y - (y & 7);
                if (colors.is_uniform()) {
                    if (!colors.uniform.is_empty()) {
                        return {y, false};
                    }
                    y = bottom - 1;
                    continue;
                }
                for (; y >= bottom; --y) {
                    const auto index = first + 8 * (y & 7);
                    if (!colors.at(static_cast<std::size_t>(index)).is_empty()) {
                        return {y, false};
                    }
                }
            }
            continue;
        }
        const auto kind = layer.grid->chunk_kind(coord);
        if (kind != world_chunk_kind::air) {
            return {y, kind == world_chunk_kind::unknown};
        }
        y = floor - 1;
    }
    return {::vw::content::top_map::none, false};
}

// см. docs/architecture/world.md#свет-мира
auto world_grid_system::settle_tops_(
    chunk_layer& layer, vec3i chunk_coord, const light_rows* rows
) -> cell_span {
    cell_span moved;
    const vec2i column{chunk_coord.x, chunk_coord.z};
    const auto voxels = model_at_(layer, chunk_coord);
    auto* tops        = layer.grid->edit_tops(column);
    if (tops == nullptr || !voxels.valid()) {
        return moved;
    }
    const vec3i low  = chunk_coord * chunk::size;
    const auto place = [&](int32 x, int32 z, int32 found) {
        const int32 held = tops->at(x, z);
        if (held != found) {
            constexpr int32 below = ::vw::content::world_chunk_min_y * chunk::size;
            moved.add(std::max(held, below), std::max(found, below));
            if (rows != nullptr) {
                layer.light_spans[static_cast<std::size_t>(z * chunk::size + x)].add(
                    std::max(held, below), std::max(found, below)
                );
            }
            tops->set(x, z, found);
        }
    };
    const auto lower = [&](int32 x, int32 z, int32 from) {
        const auto [found, unresolved] = find_top_(layer, {low.x + x, from, low.z + z});
        if (unresolved) {
            tops->set_unresolved(found >> 6);
        }
        place(x, z, found);
    };
    if (rows != nullptr) {
        for (int32 z = 0; z < chunk::size; ++z) {
            for (uint64 row = (*rows)[static_cast<std::size_t>(z)]; row != 0; row &= row - 1) {
                const int32 x    = std::countr_zero(row);
                const auto span  = layer.light_spans[static_cast<std::size_t>(z * chunk::size + x)];
                const int32 held = tops->at(x, z);
                if (span.high < held) {
                    continue;
                }
                int32 y = span.high;
                while (y >= span.low && y > held && voxels.voxel_at({x, y - low.y, z}).is_empty()) {
                    --y;
                }
                if (y >= span.low && y > held) {
                    place(x, z, y);
                } else if (held >= span.low && voxels.voxel_at({x, held - low.y, z}).is_empty()) {
                    lower(x, z, held - 1);
                }
            }
        }
    } else {
        ::vw::content::top_map own;
        auto occupancy = std::make_unique<::vw::content::voxel_occupancy>();
        if (::vw::content::build_x_rows(voxels, *occupancy)) {
            own.cover(chunk_coord.y, *occupancy);
        }
        for (int32 z = 0; z < chunk::size; ++z) {
            for (int32 x = 0; x < chunk::size; ++x) {
                const int32 held = tops->at(x, z);
                const int32 here = own.at(x, z);
                if (here >= held) {
                    place(x, z, here);
                } else if (held >= low.y && held < low.y + chunk::size) {
                    if (here != ::vw::content::top_map::none) {
                        place(x, z, here);
                    } else {
                        lower(x, z, low.y - 1);
                    }
                }
            }
        }
        tops->set_resolved(chunk_coord.y);
    }
    if (moved.any()) {
        tops->settle();
    }
    return moved;
}

auto world_grid_system::follow_sky_edits_(
    chunk_layer& layer, std::span<const light_edit> edits
) -> void {
    const vec3i coord = edits.front().coord;
    const vec3i base  = coord * chunk::size;
    const bool whole  = std::ranges::any_of(edits, &light_edit::whole);
    vec3i low         = base;
    vec3i high        = base + vec3i{chunk::size - 1};
    light_rows rows{};
    int32 before_high = ::vw::content::top_map::none;
    if (!whole) {
        std::swap(low, high);
        bool changed       = false;
        const auto include = [&](vec3i cell) {
            if (!changed) {
                layer.light_spans.resize(::vw::content::top_map::cells);
                changed = true;
            }
            const vec3i local = cell - base;
            const uint64 bit  = uint64{1} << local.x;
            auto& row         = rows[static_cast<std::size_t>(local.z)];
            auto& span =
                layer.light_spans[static_cast<std::size_t>(local.z * chunk::size + local.x)];
            if ((row & bit) == 0) {
                row |= bit;
                span = {};
            }
            span.add(cell.y, cell.y);
            for (std::size_t axis = 0; axis < 3; ++axis) {
                low[axis]  = std::min(low[axis], cell[axis]);
                high[axis] = std::max(high[axis], cell[axis]);
            }
        };
        for (const auto& edit : edits) {
            for (const auto& delta : edit.cells) {
                if (delta.before.is_empty() != delta.after.is_empty()) {
                    include(delta.cell);
                }
            }
            for (const auto cell : edit.surface) {
                include(cell);
            }
        }
        if (!changed) {
            return;
        }
        if (const auto tops = layer.grid->tops_of({coord.x, coord.z})) {
            before_high = tops->high();
        }
    }
    const auto moved = settle_tops_(layer, coord, whole ? nullptr : &rows);
    if (moved.any()) {
        low.y  = std::min(low.y, moved.low);
        high.y = std::max(high.y, moved.high);
    }
    if (whole || std::ranges::any_of(edits, &light_edit::settled)) {
        relight_(layer, low, high);
        return;
    }
    if (moved.any() && layer.light_builder) {
        const bool moving =
            std::ranges::any_of(edits, [](const auto& edit) { return !edit.surface.empty(); });
        const uint32 limit = moving ?
            light_settings_.voxels_per_tick :
            std::max(light_settings_.voxels_per_tick, light_settings{}.voxels_per_tick);
        uint64 probes      = 0;
        for (int32 z = low.z - base.z; z <= high.z - base.z; ++z) {
            for (uint64 row = rows[static_cast<std::size_t>(z)]; row != 0; row &= row - 1) {
                const int32 x   = std::countr_zero(row);
                const auto span = layer.light_spans[static_cast<std::size_t>(z * chunk::size + x)];
                probes += static_cast<uint32>(span.high - span.low + 1);
            }
            if (probes > limit) {
                relight_(layer, low, high);
                return;
            }
        }
    }
    if (!spread_edit_(layer, low, high, before_high)) {
        relight_(layer, low, high);
        return;
    }
    for (int32 z = low.z - base.z; z <= high.z - base.z; ++z) {
        uint64 row = rows[static_cast<std::size_t>(z)];
        while (row != 0) {
            const int32 x = std::countr_zero(row);
            row &= row - 1;
            const auto span = layer.light_spans[static_cast<std::size_t>(z * chunk::size + x)];
            int32 end       = x;
            while (row != 0 && std::countr_zero(row) == end + 1) {
                const auto next =
                    layer.light_spans[static_cast<std::size_t>(z * chunk::size + end + 1)];
                if (next.low != span.low || next.high != span.high) {
                    break;
                }
                ++end;
                row &= row - 1;
            }
            layer.relight.note_span(
                {base.x + x, span.low, base.z + z}, {base.x + end, span.high, base.z + z}
            );
        }
    }
}

// см. docs/architecture/world.md#свет-мира
auto world_grid_system::follow_edits_(
    chunk_layer& layer
) -> void {
    auto& grid             = *layer.grid;
    const auto since       = layer.light_since;
    const auto changes     = grid.occupancy_changes_since(since);
    const auto edits       = grid.edits_since(layer.light_edit_since);
    layer.light_since      = grid.occupancy_serial();
    layer.light_edit_since = grid.edit_serial();
    auto& pending          = layer.light_edits;
    if (!changes || !edits) {
        grid.for_each_chunk([&](vec3i coord, const chunk&) {
            pending.push_back({.coord = coord, .whole = true});
        });
    } else {
        auto& projected = layer.light_projections;
        projected.assign(changes->size(), 0);
        for (const auto& batch : *edits) {
            for (const auto& delta : batch.chunks) {
                pending.push_back(
                    {.coord   = delta.coord,
                     .cells   = delta.motion_only || !batch.moves.empty() ?
                           std::span<const cell_delta>{} :
                           batch.cells_of(delta),
                     .surface = delta.surface_cells,
                     .whole   = delta.settled && delta.surface_cells.empty(),
                     .settled = delta.settled}
                );
                if (delta.occupancy_serial > since && delta.occupancy_serial <= layer.light_since) {
                    projected[static_cast<std::size_t>(delta.occupancy_serial - since - 1)] = 1;
                }
            }
        }
        for (std::size_t i = 0; i < changes->size(); ++i) {
            const auto& change = (*changes)[i];
            if (change.whole_column || projected[i] ||
                std::ranges::contains(layer.arrivals, change.chunk)) {
                continue;
            }
            pending.push_back({.coord = change.chunk, .whole = true});
        }
    }
    layer.arrivals.clear();
    if (pending.empty()) {
        return;
    }
    std::ranges::sort(pending, {}, [](const light_edit& edit) {
        return std::tuple{edit.coord.x, edit.coord.z, -edit.coord.y};
    });
    auto groups =
        pending | std::views::chunk_by([](const light_edit& a, const light_edit& b) {
            return a.coord == b.coord;
        });
    for (auto group : groups) {
        const vec3i coord = group.front().coord;
        auto* held        = grid.get_chunk(coord);
        if (held == nullptr || held->get_volume() == nullptr) {
            continue;
        }
        if (saver_) {
            saver_->track(coord);
        }
        auto& volume = *held->get_volume();
        if (!volume.is_lit()) {
            auto sky = grid.take_air_sky(coord);
            volume.set_light(
                sky ? std::move(*sky) : ::vw::content::light_field{grid.absent_sky(coord)}
            );
        }
    }
    for (auto group : groups) {
        if (grid.has_chunk(group.front().coord)) {
            follow_sky_edits_(layer, group);
        }
    }
    pending.clear();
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
    if (spawn == nullptr || !chunks_.grid) {
        return invalid_entity;
    }
    const vec3i cell  = (chunk_coord * chunk::size) + record.cell;
    const entity made = (*spawn)(
        *world_,
        {.record                = record,
         .cell                  = cell,
         .world_units_per_voxel = chunks_.grid->world_units_per_voxel()}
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
    vec3i chunk_coord
) -> void {
    orphan_fixtures_.erase(chunk_coord);
    const auto found = stored_fixtures_.find(chunk_coord);
    if (found == stored_fixtures_.end()) {
        return;
    }
    const std::vector<entity> doomed = std::move(found->second);
    stored_fixtures_.erase(found);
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
    if (!chunks_.grid) {
        return std::unexpected(world_edit_error::closed);
    }
    const vec3i chunk_coord =
        chunks_.grid->world_to_chunk_coord(cell * chunks_.grid->world_units_per_voxel());
    if (!::vw::content::inside_world(chunk_coord)) {
        return std::unexpected(world_edit_error::outside_world);
    }
    if (!chunks_.grid->chunk_known(chunk_coord)) {
        return std::unexpected(world_edit_error::unknown_column);
    }
    if (chunks_.grid->ensure_chunk(chunk_coord) == nullptr) {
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
