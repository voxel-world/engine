module vw.world;

import std;
import vw.core;
import vw.world.content;
import :simulation.cell_step;

namespace vw::ecs {
namespace {
constexpr vec3i down{0, -1, 0};
constexpr uint64 stagger_ticks = 6;

auto page_of(
    vec3i cell
) -> vec3i {
    return {cell.x >> 3, cell.y >> 3, cell.z >> 3};
}

auto index_of(
    vec3i at
) -> std::size_t {
    return static_cast<std::size_t>((at.x & 7) + ((at.z & 7) << 3) + ((at.y & 7) << 6));
}

auto offset_of(
    int32 index
) -> vec3i {
    return {index & 7, index >> 6, (index >> 3) & 7};
}

auto local_of(
    vec3i cell
) -> vec3i {
    return {cell.x & 63, cell.y & 63, cell.z & 63};
}

auto start_delay(
    vec3i cell, uint64 tick
) -> uint64 {
    const uint64 key = uint64{static_cast<uint16>(cell.x)} |
        (uint64{static_cast<uint16>(cell.z)} << 16U) | (uint64{static_cast<uint16>(cell.y)} << 32U);
    uint64 mixed = key + tick * 0x9E3779B97F4A7C15ULL;
    mixed        = (mixed ^ (mixed >> 30U)) * 0xBF58476D1CE4E5B9ULL;
    mixed        = (mixed ^ (mixed >> 27U)) * 0x94D049BB133111EBULL;
    return (mixed ^ (mixed >> 31U)) % (stagger_ticks + 1);
}

template <std::size_t Stride>
constexpr auto first_face() -> cell_activity {
    cell_activity result;
    for (std::size_t bit = 0; bit < result.size(); ++bit) {
        if ((bit / Stride) % 8 == 0) {
            result.set(bit);
        }
    }
    return result;
}

auto mark_page(
    world_grid& grid, vec3i page, const cell_page* work, world_edit_batch& batch
) -> void {
    const vec3i coord = page_of(page);
    auto* held        = grid.get_chunk(coord);
    const auto index  = index_of(page);
    if (!held) {
        return;
    }
    cell_activity cells;
    if (work) {
        cells = work->blocked;
        for (const auto& turn : work->turns) {
            cells |= turn.cells;
        }
    }
    if (!held->set_active_cells(index, cells)) {
        return;
    }
    auto it = std::ranges::find(batch.chunks, coord, &chunk_delta::coord);
    if (it == batch.chunks.end()) {
        batch.chunks.push_back({.coord = coord});
        it = std::prev(batch.chunks.end());
    }
    it->activity     = true;
    it->active_pages = held->activity();
    it->active_cells.push_back({static_cast<uint16>(index), cells});
}

template <typename F>
auto for_active_bits(
    const cell_activity& cells, F visit
) -> void {
    constexpr cell_activity mask{std::numeric_limits<uint64>::max()};
    for (int32 base = 0; base < 512; base += 64) {
        auto row = ((cells >> static_cast<std::size_t>(base)) & mask).to_ullong();
        while (row != 0) {
            const auto bit    = base + std::countr_zero(row);
            const auto offset = offset_of(bit);
            const auto index  = ::vw::content::voxel_page_local_index(offset.x, offset.y, offset.z);
            visit(static_cast<std::size_t>(bit), offset, static_cast<std::size_t>(index));
            row &= row - 1;
        }
    }
}

auto simulate_cells(
    cell_step_job& job
) -> void {
    const auto& input = job.input;
    auto& result      = job.result;
    const auto page   = input.turn.page;
    const auto part   = input.voxels.page_at({page.x & 7, page.y & 7, page.z & 7});
    for_active_bits(input.cells, [&](std::size_t bit, vec3i offset, std::size_t index) {
        const voxel value{part.colors.at(index), part.materials.at(index)};
        if (value.is_empty() || !(*input.simulated)[value.material.value]) {
            return;
        }
        const auto from = page * 8 + offset;
        const auto to   = from + down;
        if (offset.y != 0) {
            if (!part.colors.at(index - 8).is_empty()) {
                result.settled.set(bit);
                return;
            }
        } else if ((from.y & 63) != 0) {
            if (!input.voxels.voxel_at(local_of(to)).is_empty()) {
                result.settled.set(bit);
                return;
            }
        } else {
            if (input.frozen) {
                result.blocked.set(bit);
                return;
            }
            if (input.closed ||
                (input.below.valid() && !input.below.voxel_at(local_of(to)).is_empty())) {
                result.settled.set(bit);
                return;
            }
        }
        result.moves.push_back({from, to, value, part.states.at(index)});
    });
}
}  // namespace

auto world_grid::publish_edits_(
    world_edit_batch& batch
) -> void {
    batch.tick = world_->tick_count() + (world_->is_ticking() ? 0 : 1);
    if (world_->system<cell_simulation_system>().settings().enabled) {
        cells_.publish(*this, batch);
    }
    update_motion_(batch);
    edits_.publish(batch);
}

auto world_grid::wake_cells(
    vec3i low, vec3i high
) -> void {
    if (!world_->system<cell_simulation_system>().settings().enabled || low.x > high.x ||
        low.y > high.y || low.z > high.z) {
        return;
    }
    world_edit_batch batch;
    batch.tick = world_->tick_count() + (world_->is_ticking() ? 0 : 1);
    cells_.wake_box(*this, low, high, batch);
    edits_.publish(batch);
}

auto world_grid::wake_cells(
    vec3f center, float32 radius
) -> void {
    if (!world_->system<cell_simulation_system>().settings().enabled || radius <= 0.0F ||
        !std::isfinite(radius) || !std::isfinite(center.x) || !std::isfinite(center.y) ||
        !std::isfinite(center.z)) {
        return;
    }
    world_edit_batch batch;
    batch.tick = world_->tick_count() + (world_->is_ticking() ? 0 : 1);
    cells_.wake_sphere(*this, center, radius, batch);
    edits_.publish(batch);
}

auto world_grid::note_fixture_edit_(
    const fixture_entry& entry, bool added
) -> void {
    world_edit_batch direct;
    auto& batch = publishing_ ? *publishing_ : direct;
    batch.fixtures.push_back(
        {entry.owner,
         added ? physics::cell_box{} : entry.cells,
         added ? entry.cells : physics::cell_box{}}
    );
    if (!publishing_) {
        publish_edits_(batch);
    }
}

auto world_grid::restore_cells_(
    vec3i coord
) -> void {
    if (!world_->system<cell_simulation_system>().settings().enabled) {
        return;
    }
    world_edit_batch batch;
    batch.tick = world_->tick_count() + 1;
    cells_.restore(*this, coord, batch);
    edits_.publish(batch);
}

auto cell_schedule::update_deadline_(
    vec3i page, std::optional<uint64> before, std::optional<uint64> after
) -> void {
    if (before == after) {
        return;
    }
    if (before) {
        const auto group = turns_.find(*before);
        group->second.erase(page);
        if (group->second.empty()) {
            turns_.erase(group);
        }
        --scheduled_;
        if (*before <= now_) {
            --deferred_;
        }
    }
    if (after) {
        turns_[*after].insert(page);
        ++scheduled_;
        if (*after <= now_) {
            ++deferred_;
        }
    }
}

auto cell_schedule::schedule_(
    vec3i page, cell_page& work, uint64 tick, const cell_activity& cells
) -> void {
    const auto slot = std::ranges::lower_bound(work.turns, tick, {}, &cell_due::tick);
    if (slot != work.turns.end() && slot->tick == tick) {
        slot->cells |= cells;
        return;
    }
    const auto before = work.deadline();
    work.turns.insert(slot, cell_due{tick, cells});
    update_deadline_(page, before, work.deadline());
}

auto cell_schedule::activate_(
    world_grid& grid, vec3i cell, voxel value, const world_edit_batch& batch, flight_hint* flight
) -> void {
    const auto& materials = grid.world_->catalog().materials;
    if (value.is_empty() || !materials.simulated()[value.material.value]) {
        return;
    }
    const auto period = materials.get(value.material).physics.period_ticks;
    const auto tick   = grid.world_->tick_count();
    const auto page   = page_of(cell);
    const auto bit    = index_of(cell);
    auto& work        = *pages_.try_emplace(page).first;
    if (work.blocked[bit] ||
        std::ranges::any_of(work.turns, [bit](const cell_due& slot) { return slot.cells[bit]; })) {
        return;
    }
    cell_activity cells;
    cells.set(bit);
    uint64 due = tick + period;
    if (!flight && !restoring_) {
        if (grid.world_->system<cell_simulation_system>().settings().stagger) {
            due = std::max({batch.tick, now_ + 1, tick + start_delay(cell, batch.tick)});
        } else {
            due -= tick % period;
        }
    }
    if (flight) {
        if (const auto* below = grid.moving_slots_.find(cell + down)) {
            due = std::max(due, grid.moving_[*below].next_tick);
        }
        due =
            reserve_(page, due, grid.world_->system<cell_simulation_system>().settings(), *flight);
    }
    schedule_(page, work, due, cells);
    if (flight) {
        work.flying.set(bit);
    }
    if (!restoring_) {
        note_activity_(page);
    }
}

auto cell_schedule::note_activity_(
    vec3i page
) -> void {
    if (touched_pages_.empty() || touched_pages_.back() != page) {
        touched_pages_.push_back(page);
    }
}

auto cell_schedule::flush_activity_(
    world_grid& grid, world_edit_batch& batch
) -> void {
    std::ranges::sort(touched_pages_, cell_page_order{});
    const auto duplicate = std::ranges::unique(touched_pages_);
    for (auto it = touched_pages_.begin(); it != duplicate.begin(); ++it) {
        mark_page(grid, *it, pages_.find(*it), batch);
    }
    touched_pages_.clear();
}

auto cell_schedule::wake_box(
    world_grid& grid, vec3i low, vec3i high, world_edit_batch& batch
) -> void {
    const vec3i first{low.x >> 6, low.y >> 6, low.z >> 6};
    const vec3i last{high.x >> 6, high.y >> 6, high.z >> 6};
    const auto visit = [&](vec3i coord, const chunk& held) {
        const vec3i base = coord * chunk::size;
        vec3i from;
        vec3i to;
        for (std::size_t axis = 0; axis < 3; ++axis) {
            if (coord[axis] < first[axis] || coord[axis] > last[axis]) {
                return;
            }
            from[axis] = std::max(low[axis], base[axis]) - base[axis];
            to[axis]   = std::min(high[axis], base[axis] + chunk::size - 1) - base[axis];
        }
        const auto voxels = held.get_volume()->read_voxels();
        for (int32 y = from.y; y <= to.y; ++y) {
            for (int32 z = from.z; z <= to.z; ++z) {
                for (int32 x = from.x; x <= to.x; ++x) {
                    const vec3i local{x, y, z};
                    activate_(grid, base + local, voxels.voxel_at(local), batch);
                }
            }
        }
    };
    const vec3i size     = last - first + vec3i{1};
    const uint64 columns = static_cast<uint64>(size.x) * static_cast<uint64>(size.z);
    if (columns > grid.chunk_count() ||
        columns * static_cast<uint64>(size.y) > grid.chunk_count()) {
        grid.for_each_chunk(visit);
    } else {
        for (int32 y = first.y; y <= last.y; ++y) {
            for (int32 z = first.z; z <= last.z; ++z) {
                for (int32 x = first.x; x <= last.x; ++x) {
                    const vec3i coord{x, y, z};
                    if (const auto* held = grid.find_chunk(coord)) {
                        visit(coord, *held);
                    }
                }
            }
        }
    }
    flush_activity_(grid, batch);
}

auto cell_schedule::wake_sphere(
    world_grid& grid, vec3f center, float32 radius, world_edit_batch& batch
) -> void {
    const float64 scale     = grid.world_units_per_voxel();
    const float64 radius_sq = float64{radius} * radius;
    const auto intersects   = [&](vec3i origin, int32 side) -> bool {
        float64 distance_sq = 0.0;
        for (std::size_t axis = 0; axis < 3; ++axis) {
            const float64 low = origin[axis] * scale;
            const float64 c   = center[axis];
            const auto gap    = c - std::clamp(c, low, low + side * scale);
            distance_sq += gap * gap;
        }
        return distance_sq <= radius_sq;
    };
    const auto& simulated = grid.world_->catalog().materials.simulated();
    const auto visit      = [&](vec3i coord, const chunk& held) {
        const vec3i base = coord * chunk::size;
        if (!intersects(base, chunk::size)) {
            return;
        }
        const auto voxels = held.get_volume()->read_voxels();
        for (int32 i = 0; i < 512; ++i) {
            const auto local  = offset_of(i);
            const auto origin = base + local * 8;
            if (!intersects(origin, 8)) {
                continue;
            }
            const auto page = voxels.page_at(local);
            if ((page.materials.is_uniform() && !simulated[page.materials.uniform.value]) ||
                (page.colors.is_uniform() && page.colors.uniform.is_empty())) {
                continue;
            }
            for (int32 j = 0; j < 512; ++j) {
                const auto cell  = origin + offset_of(j);
                const auto value = voxels.voxel_at(local_of(cell));
                if (!value.is_empty() && simulated[value.material.value] && intersects(cell, 1)) {
                    activate_(grid, cell, value, batch);
                }
            }
        }
    };
    constexpr int32 extent = ::vw::content::world_tiles_side * ::vw::content::tile_chunks / 2;
    const float64 width    = chunk::size * scale;
    physics::cell_box chunks;
    for (std::size_t axis = 0; axis < 3; ++axis) {
        const float64 c    = center[axis];
        const float64 low  = axis == 1 ? ::vw::content::world_chunk_min_y : -extent;
        const float64 high = axis == 1 ? ::vw::content::world_chunk_max_y : extent - 1;
        chunks.low[axis] =
            static_cast<int32>(std::clamp(std::ceil((c - radius) / width) - 1, low, high));
        chunks.high[axis] =
            static_cast<int32>(std::clamp(std::floor((c + radius) / width), low, high));
    }
    if (chunks.cell_count() > grid.chunk_count()) {
        grid.for_each_chunk(visit);
    } else {
        for (int32 y = chunks.low.y; y <= chunks.high.y; ++y) {
            for (int32 z = chunks.low.z; z <= chunks.high.z; ++z) {
                for (int32 x = chunks.low.x; x <= chunks.high.x; ++x) {
                    const vec3i coord{x, y, z};
                    if (const auto* held = grid.find_chunk(coord)) {
                        visit(coord, *held);
                    }
                }
            }
        }
    }
    flush_activity_(grid, batch);
}

auto cell_schedule::publish(
    world_grid& grid, world_edit_batch& batch
) -> void {
    if (completing_) {
        completing_ = false;
        finish_(grid, batch);
    }
    if (batch.moves.empty()) {
        const auto& simulated = grid.world_->catalog().materials.simulated();
        for (const auto& change : batch.cells) {
            if (change.before.material != change.after.material &&
                simulated[change.before.material.value]) {
                cancel_(change.cell);
            }
        }
    }
    flight_hint flight;
    for (const auto& move : batch.moves) {
        activate_(grid, move.to, move.value, batch, &flight);
    }
    const world_read_context read{grid};
    const auto wake = [&](vec3i cell) { activate_(grid, cell, read.matter_at(cell), batch); };
    wake_neighbours_(grid, batch);
    for (const auto& change : batch.cover) {
        if (read.matter_at(change.cell).is_empty()) {
            wake(change.cell - down);
        }
    }
    for (const auto& change : batch.fixtures) {
        const auto& box = change.before;
        if (box.is_empty()) {
            continue;
        }
        for (int32 x = box.low.x; x <= box.high.x; ++x) {
            for (int32 z = box.low.z; z <= box.high.z; ++z) {
                wake({x, box.high.y + 1, z});
            }
        }
    }
    flush_activity_(grid, batch);
}

auto cell_schedule::cancel_(
    vec3i cell
) -> void {
    const vec3i page = page_of(cell);
    auto* work       = pages_.find(page);
    if (!work) {
        return;
    }
    const auto bit    = index_of(cell);
    const auto before = work->deadline();
    work->blocked.reset(bit);
    if (work->flying[bit]) {
        cell_activity one;
        one.set(bit);
        release_(page, *work, one);
    }
    for (auto& slot : work->turns) {
        slot.cells.reset(bit);
    }
    std::erase_if(work->turns, [](const cell_due& slot) { return slot.cells.none(); });
    update_deadline_(page, before, work->deadline());
    if (work->turns.empty() && work->blocked.none()) {
        pages_.erase(page);
        clear_if_empty_();
    }
    note_activity_(page);
}

auto cell_schedule::clear_if_empty_() -> void {
    if (pages_.size() == 0) {
        blocked_.clear();
        checks_left_ = 0;
    }
}

auto cell_schedule::restore(
    world_grid& grid, vec3i coord, world_edit_batch& batch
) -> void {
    const auto* held = grid.find_chunk(coord);
    if (!held || held->activity().none()) {
        return;
    }
    const auto voxels     = held->get_volume()->read_voxels();
    const auto& simulated = grid.world_->catalog().materials.simulated();
    const auto active     = held->activity();
    restoring_            = true;
    for (int32 i = 0; i < 512; ++i) {
        const auto bit = static_cast<std::size_t>(i);
        if (!active[bit]) {
            continue;
        }
        const auto local  = offset_of(i);
        const auto page   = voxels.page_at(local);
        const auto* cells = held->active_cells(bit);
        const auto key    = coord * 8 + local;
        if (page.materials.is_uniform() && !simulated[page.materials.uniform.value]) {
            if (cells) {
                mark_page(grid, key, nullptr, batch);
            }
            continue;
        }
        const auto origin = key * 8;
        for (int32 index = 0; index < 512; ++index) {
            if (cells && !(*cells)[static_cast<std::size_t>(index)]) {
                continue;
            }
            const auto cell  = origin + offset_of(index);
            const auto value = voxels.voxel_at(local_of(cell));
            if (!value.is_empty() && simulated[value.material.value]) {
                activate_(grid, cell, value, batch);
            }
        }
        if (const auto* work = pages_.find(key); cells || work) {
            mark_page(grid, key, work, batch);
        }
    }
    restoring_ = false;
}

auto cell_schedule::forget(
    vec3i coord
) -> void {
    if (pages_.size() == 0) {
        return;
    }
    for (int32 i = 0; i < 512; ++i) {
        const auto page = coord * 8 + offset_of(i);
        if (auto* work = pages_.find(page)) {
            update_deadline_(page, work->deadline(), std::nullopt);
            release_(page, *work, work->flying);
            pages_.erase(page);
        }
    }
    clear_if_empty_();
}

auto cell_schedule::resume_(
    world_grid& grid, const residency_planner& planner, uint32 budget
) -> void {
    const auto count = std::min<std::size_t>(checks_left_, budget);
    checks_left_ -= count;
    for (std::size_t index = 0; index < count; ++index) {
        const auto page = blocked_.front();
        blocked_.pop_front();
        auto* work = pages_.find(page);
        if (!work || work->blocked.none()) {
            continue;
        }
        const auto coord = page_of(page);
        if (!planner.is_near(coord) ||
            ((page.y & 7) == 0 && (work->blocked >> 64).none() &&
             (!planner.is_near(coord + down) || !grid.chunk_known(coord + down)))) {
            blocked_.push_back(page);
            continue;
        }
        const auto mask = std::exchange(work->blocked, {});
        const auto now  = grid.world_->tick_count();
        for (int32 i = 0; i < 512; ++i) {
            if (!mask[static_cast<std::size_t>(i)]) {
                continue;
            }
            const auto cell  = page * 8 + offset_of(i);
            const auto value = grid.matter_at(cell);
            const auto period =
                grid.world_->catalog().materials.get(value.material).physics.period_ticks;
            cell_activity one;
            one.set(static_cast<std::size_t>(i));
            schedule_(page, *work, period ? now + (period - now % period) % period : now, one);
        }
    }
}

auto cell_schedule::prepare_(
    world_grid& grid,
    const residency_planner& planner,
    const page_turn& turn,
    const cell_activity& cells
) -> bool {
    if (count_ == jobs_.size()) {
        jobs_.emplace_back();
    }
    auto& job = jobs_[count_++];
    job.result.moves.clear();
    job.result.blocked.reset();
    job.result.deferred.reset();
    job.result.settled.reset();
    auto& input = job.input;
    input       = {
              .turn = turn, .cells = cells, .simulated = &grid.world_->catalog().materials.simulated()
    };
    const vec3i coord  = page_of(turn.page);
    const auto* source = grid.find_chunk(coord);
    if (!source || !planner.is_near(coord)) {
        input.outside = true;
        return true;
    }
    const auto hold = [&](const chunk& held, ::vw::content::model_view& view) {
        auto snapshot = held.get_model().snapshot();
        if (!snapshot) {
            return false;
        }
        snapshots_.push_back(std::move(*snapshot));
        view = snapshots_.back().read();
        return true;
    };
    if (!hold(*source, input.voxels)) {
        return false;
    }
    if ((turn.page.y & 7) == 0) {
        const auto target = coord + down;
        const auto kind   = grid.chunk_kind(target);
        input.closed      = kind == world_chunk_kind::stone || !::vw::content::inside_world(target);
        input.frozen =
            !input.closed && (!planner.is_near(target) || kind == world_chunk_kind::unknown);
        if (!input.frozen && kind == world_chunk_kind::data) {
            return hold(*grid.find_chunk(target), input.below);
        }
    }
    return true;
}

auto cell_schedule::next_tick(
    vec3i cell
) const -> uint64 {
    const auto bit = index_of(cell);
    for (const auto& turn : pages_.find(page_of(cell))->turns) {
        if (turn.cells[bit]) {
            return turn.tick;
        }
    }
    std::terminate();
}

// см. docs/architecture/world.md#клеточная-симуляция
auto cell_schedule::reserve_(
    vec3i page, uint64 earliest, const cell_simulation_settings& settings, flight_hint& hint
) -> uint64 {
    const bool waiting   = deferred_ && settings.checks_per_tick && settings.starts_per_tick;
    const auto allowance = [waiting](uint32 limit, uint32 starts) {
        if (!waiting || limit <= 1) {
            return limit;
        }
        return limit - std::min(starts, std::max(1U, limit / 4));
    };
    const auto moves = allowance(settings.moves_per_tick, settings.starts_per_tick);
    const auto pages = allowance(settings.pages_per_tick, settings.pages_per_tick);
    const bool alternate =
        waiting && (settings.moves_per_tick == 1 || settings.pages_per_tick == 1);
    uint64 tick = earliest;
    if (hint.slot && hint.earliest == earliest && hint.page == page) {
        if (hint.slot->moves < moves) {
            ++hint.slot->moves;
            return hint.tick;
        }
        tick = hint.tick + 1;
    }
    auto slot = flights_.lower_bound(tick);
    for (;; ++tick) {
        if (alternate && tick % 4 == 0) {
            if (slot != flights_.end() && slot->first == tick) {
                ++slot;
            }
            continue;
        }
        if (slot == flights_.end() || slot->first != tick) {
            slot = flights_.try_emplace(slot, tick);
        }
        auto& next = slot->second;
        if (next.moves < moves && (next.pages.size() < pages || next.pages.contains(page))) {
            next.pages.insert(page);
            ++next.moves;
            hint = {page, earliest, tick, &next};
            return tick;
        }
        ++slot;
    }
}

auto cell_schedule::release_(
    vec3i page, cell_page& work, const cell_activity& cells
) -> void {
    const auto removed = work.flying & cells;
    if (removed.none()) {
        return;
    }
    work.flying &= ~removed;
    for (const auto& turn : work.turns) {
        const auto count = static_cast<uint32>((turn.cells & removed).count());
        if (!count) {
            continue;
        }
        const auto slot = flights_.find(turn.tick);
        slot->second.moves -= count;
        if (!slot->second.moves) {
            flights_.erase(slot);
        } else if ((turn.cells & work.flying).none()) {
            slot->second.pages.erase(page);
        }
    }
}

auto cell_schedule::select_(
    world_grid& grid,
    const residency_planner& planner,
    const cell_simulation_settings& settings,
    uint32& checks
) -> bool {
    count_ = 0;
    candidates_.clear();
    for (const auto& [tick, slot] : flights_) {
        if (tick > now_ || count_ == settings.pages_per_tick) {
            break;
        }
        for (const auto page : slot.pages) {
            if (count_ == settings.pages_per_tick) {
                break;
            }
            auto& work = *pages_.find(page);
            if (work.job < count_ && jobs_[work.job].input.turn.page == page) {
                continue;
            }
            cell_activity flying;
            for (const auto& turn : work.turns) {
                if (turn.tick > now_) {
                    break;
                }
                flying |= turn.cells & work.flying;
            }
            work.job = count_;
            if (!prepare_(grid, planner, {page, tick}, flying)) {
                return false;
            }
            jobs_[work.job].input.flying = flying;
        }
    }
    for (const auto& [tick, pages] : turns_) {
        if (tick > now_ || checks == settings.checks_per_tick) {
            break;
        }
        for (const auto page : pages) {
            if (checks == settings.checks_per_tick) {
                return true;
            }
            auto& work        = *pages_.find(page);
            const bool shared = work.job < count_ && jobs_[work.job].input.turn.page == page;
            if (!shared && count_ == settings.pages_per_tick) {
                return true;
            }
            cell_activity cells;
            auto left       = settings.checks_per_tick - checks;
            uint64 last_due = now_;
            for (const auto& turn : work.turns) {
                if (!left || turn.tick > last_due) {
                    break;
                }
                auto pending    = turn.cells & ~work.flying;
                const auto size = static_cast<uint32>(pending.count());
                if (settings.stagger && size != 0 && cells.none()) {
                    last_due = std::min(now_, turn.tick + stagger_ticks / 2 - 1);
                }
                if (size > left) {
                    for (std::size_t bit = 0; bit < pending.size(); ++bit) {
                        if (pending[bit] && --left == 0) {
                            pending &= cell_activity{}.set() >> (pending.size() - bit - 1);
                            break;
                        }
                    }
                } else {
                    left -= size;
                }
                cells |= pending;
            }
            if (cells.none()) {
                continue;
            }
            if (shared) {
                jobs_[work.job].input.cells |= cells;
            } else {
                work.job = count_;
                if (!prepare_(grid, planner, {page, tick}, cells)) {
                    return false;
                }
            }
            candidates_.push_back(work.job);
            checks += static_cast<uint32>(cells.count());
        }
    }
    return true;
}

auto cell_schedule::collect_(
    world_grid& grid, const cell_simulation_settings& settings, uint32& starts, uint32& late
) -> void {
    moves_.clear();
    for (std::size_t i = 0; i < count_; ++i) {
        auto& job = jobs_[i];
        if (job.input.flying.none()) {
            continue;
        }
        for (const auto& move : job.result.moves) {
            const auto bit = index_of(move.from);
            if (!job.input.flying[bit]) {
                continue;
            }
            if (grid.fixture_at(move.to).is_valid()) {
                job.result.settled.set(bit);
                continue;
            }
            if (moves_.size() >= settings.moves_per_tick) {
                job.result.deferred.set(bit);
                continue;
            }
            const auto* slot = grid.moving_slots_.find(move.from);
            if (slot && grid.moving_[*slot].next_tick < now_) {
                ++late;
            }
            moves_.push_back(move);
        }
    }
    for (const auto index : candidates_) {
        auto& job        = jobs_[index];
        const auto& work = *pages_.find(job.input.turn.page);
        for (const auto& turn : work.turns) {
            if (turn.tick > now_) {
                break;
            }
            const auto pending = turn.cells & job.input.cells & ~job.input.flying;
            if (pending.none()) {
                continue;
            }
            for (const auto& move : job.result.moves) {
                const auto bit = index_of(move.from);
                if (!pending[bit]) {
                    continue;
                }
                if (grid.fixture_at(move.to).is_valid()) {
                    job.result.settled.set(bit);
                    continue;
                }
                if (starts >= settings.starts_per_tick ||
                    moves_.size() >= settings.moves_per_tick) {
                    job.result.deferred.set(bit);
                    continue;
                }
                ++starts;
                moves_.push_back(move);
            }
        }
    }
}

auto cell_schedule::wake_neighbours_(
    world_grid& grid, const world_edit_batch& batch
) -> void {
    const world_read_context read{grid};
    const bool direct = batch.cells.size() <= 16;
    const auto obtain = [&](vec3i page) -> cell_wake_page& {
        const auto [mask, created] = neighbours_.try_emplace(page);
        if (created) {
            wake_pages_.push_back(page);
        }
        return *mask;
    };
    for (const auto& change : batch.cells) {
        if (change.before == change.after) {
            continue;
        }
        if (batch.moves.empty()) {
            activate_(grid, change.cell, change.after, batch);
        }
        if (direct) {
            for (const auto side : spatial::cube::face_offsets) {
                const auto cell = change.cell + side;
                activate_(grid, cell, read.matter_at(cell), batch);
            }
        } else {
            obtain(page_of(change.cell)).changed.set(index_of(change.cell));
        }
    }
    const auto changed_pages = wake_pages_.size();
    for (std::size_t i = 0; i < changed_pages; ++i) {
        const auto page    = wake_pages_[i];
        const auto changed = neighbours_.find(page)->changed;
        cell_activity inside;
        const auto spread = [&]<std::size_t Stride>(vec3i axis) {
            constexpr auto low  = first_face<Stride>();
            constexpr auto high = low << (7 * Stride);
            inside |= ((changed & ~low) >> Stride) | ((changed & ~high) << Stride);
            if ((changed & low).any()) {
                obtain(page - axis).neighbours |= (changed & low) << (7 * Stride);
            }
            if ((changed & high).any()) {
                obtain(page + axis).neighbours |= (changed & high) >> (7 * Stride);
            }
        };
        spread.template operator()<1>({1, 0, 0});
        spread.template operator()<8>({0, 0, 1});
        spread.template operator()<64>({0, 1, 0});
        neighbours_.find(page)->neighbours |= inside;
    }
    const auto& simulated = grid.world_->catalog().materials.simulated();
    for (const auto page : wake_pages_) {
        auto cells = neighbours_.find(page)->neighbours;
        neighbours_.erase(page);
        if (const auto* work = pages_.find(page)) {
            cells &= ~work->blocked;
            for (const auto& turn : work->turns) {
                cells &= ~turn.cells;
            }
        }
        if (cells.none()) {
            continue;
        }
        const auto* held = read.find_chunk(page_of(page));
        if (!held) {
            continue;
        }
        const auto voxels = held->get_volume()->read_voxels();
        const auto part   = voxels.page_at({page.x & 7, page.y & 7, page.z & 7});
        if ((part.materials.is_uniform() && !simulated[part.materials.uniform.value]) ||
            (part.colors.is_uniform() && part.colors.uniform.is_empty())) {
            continue;
        }
        const auto base = page * 8;
        for_active_bits(cells, [&](std::size_t, vec3i offset, std::size_t index) {
            const auto color = part.colors.at(index);
            if (!color.is_empty()) {
                activate_(grid, base + offset, {color, part.materials.at(index)}, batch);
            }
        });
    }
    wake_pages_.clear();
}

auto cell_schedule::finish_(
    world_grid& grid, world_edit_batch& batch
) -> void {
    batch.moves.assign(moves_.begin(), moves_.end());
    for (std::size_t i = 0; i < count_; ++i) {
        const auto& job = jobs_[i];
        const auto page = job.input.turn.page;
        if (job.result.settled.any() && grid.motion_regions_.contains(page_of(page))) {
            for (int32 bit = 0; bit < 512; ++bit) {
                if (job.result.settled[static_cast<std::size_t>(bit)]) {
                    grid.settle_motion_(page * 8 + offset_of(bit), batch);
                }
            }
        }
        auto& current = *pages_.find(page);
        if (job.result.blocked.any()) {
            if (current.blocked.none()) {
                blocked_.push_back(page);
            }
            current.blocked |= job.result.blocked;
        }
        const auto before   = current.deadline();
        const auto consumed = job.input.cells & ~job.result.deferred;
        release_(page, current, consumed);
        std::erase_if(current.turns, [&](cell_due& turn) {
            turn.cells &= ~consumed;
            return turn.cells.none();
        });
        update_deadline_(page, before, current.deadline());
        if (current.turns.empty() && current.blocked.none()) {
            pages_.erase(page);
        }
        note_activity_(page);
    }
    clear_if_empty_();
}

auto cell_schedule::apply_(
    world_grid& grid
) -> bool {
    if (moves_.empty()) {
        completing_ = true;
        world_edit_batch batch;
        grid.publish_edits_(batch);
        return true;
    }
    auto edit = grid.begin_edit();
    if (!edit) {
        return false;
    }
    if (!edit->stage_moves_(moves_)) {
        return false;
    }
    completing_ = true;
    return edit->commit().has_value();
}

auto cell_schedule::run(
    world_grid& grid,
    const residency_planner& planner,
    task_executor& executor,
    const cell_simulation_settings& settings,
    cell_simulation_stats& stats
) -> void {
    if (checks_left_ != 0) {
        resume_(grid, planner, settings.pages_per_tick);
    }
    const auto now = grid.world_->tick_count();
    for (auto it = turns_.upper_bound(now_); it != turns_.end() && it->first <= now; ++it) {
        deferred_ += static_cast<uint32>(it->second.size());
    }
    now_ = now;
    if (!deferred_) {
        stats.ready_pages    = scheduled_;
        stats.deferred_pages = deferred_;
        return;
    }
    uint32 checks = 0;
    bool complete = select_(grid, planner, settings, checks);
    if (complete && count_ != 0) {
        uint32 active = 0;
        for (std::size_t i = 0; i < count_; ++i) {
            active += static_cast<uint32>(jobs_[i].input.cells.count());
        }
        constexpr uint32 local_limit = 16384;
        if (active <= local_limit) {
            for (std::size_t i = 0; i < count_; ++i) {
                auto& job = jobs_[i];
                if (job.input.outside) {
                    job.result.blocked = job.input.cells;
                } else {
                    simulate_cells(job);
                    ++stats.jobs;
                }
            }
        } else {
            task_group<cell_step_job*> group{
                executor, [](uint32, cell_step_job*& job) { simulate_cells(*job); }
            };
            for (std::size_t i = 0; i < count_; ++i) {
                auto& job = jobs_[i];
                if (job.input.outside) {
                    job.result.blocked = job.input.cells;
                } else if (group.submit(&job)) {
                    ++stats.jobs;
                } else {
                    complete = false;
                    break;
                }
            }
            group.wait();
        }
        stats.pages += count_;
        stats.checks += checks;
    }
    snapshots_.clear();
    if (complete && count_ != 0) {
        uint32 starts = 0;
        uint32 late   = 0;
        collect_(grid, settings, starts, late);
        complete = apply_(grid);
        if (complete) {
            stats.moves += moves_.size();
            stats.starts += starts;
            stats.late_moves += late;
        }
    }
    if (!complete) {
        completing_ = false;
        ++stats.retries;
    }
    stats.ready_pages    = scheduled_;
    stats.deferred_pages = deferred_;
}

}  // namespace vw::ecs
