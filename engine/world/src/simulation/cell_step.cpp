module vw.world;

import std;
import vw.core;
import vw.world.content;
import :simulation.cell_step;

namespace vw::ecs {
namespace {
constexpr vec3i down{0, -1, 0};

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

auto mark_page(
    world_grid& grid, vec3i page, bool active, world_edit_batch& batch
) -> void {
    const vec3i coord = page_of(page);
    auto* held        = grid.get_chunk(coord);
    const auto index  = index_of(page);
    if (!held || held->activity()[index] == active) {
        return;
    }
    auto mask   = held->activity();
    mask[index] = active;
    held->set_activity(mask);
    auto it = std::ranges::find(batch.chunks, coord, &chunk_delta::coord);
    if (it == batch.chunks.end()) {
        batch.chunks.push_back({.coord = coord});
        it = std::prev(batch.chunks.end());
    }
    it->activity     = true;
    it->active_pages = mask;
}

auto simulate_cells(
    cell_step_job& job
) -> void {
    const auto& input = job.input;
    auto& result      = job.result;
    for (int32 i = 0; i < 512; ++i) {
        if (!input.cells[static_cast<std::size_t>(i)]) {
            continue;
        }
        const auto from  = input.turn.page * 8 + offset_of(i);
        const auto local = local_of(from);
        const auto value = input.voxels.voxel_at(local);
        if (value.is_empty() || !(*input.simulated)[value.material.value]) {
            continue;
        }
        const auto to = from + down;
        if (local.y == 0) {
            if (input.frozen) {
                result.blocked.set(static_cast<std::size_t>(i));
                continue;
            }
            if (input.closed ||
                (input.below.valid() && !input.below.voxel_at(local_of(to)).is_empty())) {
                continue;
            }
        } else if (!input.voxels.voxel_at(local + down).is_empty()) {
            continue;
        }
        result.moves.push_back({from, to, value, input.voxels.state_at(local)});
    }
}
}  // namespace

auto world_grid::publish_edits_(
    world_edit_batch& batch
) -> void {
    batch.tick = world_->tick_count() + (world_->is_ticking() ? 0 : 1);
    if (world_->system<cell_simulation_system>().settings().enabled) {
        cells_.publish(*this, batch);
    }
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
    vec3i page, uint64 tick, const cell_activity& cells
) -> void {
    auto& work = *pages_.try_emplace(page).first;
    for (auto& slot : work.turns) {
        if (slot.tick == tick) {
            slot.cells |= cells;
            return;
        }
    }
    const auto before = work.deadline();
    work.turns.push_back({tick, cells});
    update_deadline_(page, before, work.deadline());
}

auto cell_schedule::activate_(
    world_grid& grid, vec3i cell, voxel value, world_edit_batch& batch
) -> void {
    const auto& materials = grid.world_->catalog().materials;
    if (value.is_empty() || !materials.simulated()[value.material.value]) {
        return;
    }
    const auto period = materials.get(value.material).physics.period_ticks;
    const auto tick   = grid.world_->tick_count();
    const auto page   = page_of(cell);
    const auto bit    = index_of(cell);
    if (const auto* work = pages_.find(page)) {
        if (work->blocked[bit] || std::ranges::any_of(work->turns, [bit](const cell_due& slot) {
                return slot.cells[bit];
            })) {
            return;
        }
    }
    cell_activity cells;
    cells.set(bit);
    schedule_(page, tick + period - tick % period, cells);
    mark_page(grid, page, true, batch);
}

auto cell_schedule::publish(
    world_grid& grid, world_edit_batch& batch
) -> void {
    if (completing_) {
        completing_ = false;
        finish_(grid, batch);
    }
    const auto& simulated = grid.world_->catalog().materials.simulated();
    for (const auto& change : batch.cells) {
        if (change.before.material != change.after.material &&
            simulated[change.before.material.value]) {
            cancel_(grid, change.cell, batch);
        }
    }
    const world_read_context read{grid};
    const auto wake = [&](vec3i cell) { activate_(grid, cell, read.matter_at(cell), batch); };
    for (const auto& change : batch.cells) {
        if (change.before == change.after) {
            continue;
        }
        activate_(grid, change.cell, change.after, batch);
        for (const auto side : spatial::cube::face_offsets) {
            wake(change.cell + side);
        }
    }
    for (const auto& change : batch.cover) {
        wake(change.cell - down);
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
}

auto cell_schedule::cancel_(
    world_grid& grid, vec3i cell, world_edit_batch& batch
) -> void {
    const vec3i page = page_of(cell);
    auto* work       = pages_.find(page);
    if (!work) {
        return;
    }
    const auto bit    = index_of(cell);
    const auto before = work->deadline();
    work->blocked.reset(bit);
    for (auto& slot : work->turns) {
        slot.cells.reset(bit);
    }
    std::erase_if(work->turns, [](const cell_due& slot) { return slot.cells.none(); });
    update_deadline_(page, before, work->deadline());
    if (work->turns.empty() && work->blocked.none()) {
        pages_.erase(page);
        mark_page(grid, page, false, batch);
        clear_if_empty_();
    }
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
    if (!held) {
        return;
    }
    const auto voxels     = held->get_volume()->read_voxels();
    const auto& simulated = grid.world_->catalog().materials.simulated();
    const auto active     = held->activity();
    const int32 count     = active.any() ? 512 : 64;
    for (int32 i = 0; i < count; ++i) {
        const bool full = active[static_cast<std::size_t>(i)];
        if (!full && i >= 64) {
            continue;
        }
        const auto local = offset_of(i);
        const auto page  = voxels.page_at(local);
        if (page.materials.is_uniform() && !simulated[page.materials.uniform.value]) {
            continue;
        }
        const auto origin = coord * 64 + local * 8;
        const int32 limit = full ? 512 : 64;
        for (int32 index = 0; index < limit; ++index) {
            const auto cell  = origin + offset_of(index);
            const auto value = voxels.voxel_at(local_of(cell));
            if (!value.is_empty() && simulated[value.material.value]) {
                activate_(grid, cell, value, batch);
            }
        }
    }
}

auto cell_schedule::forget(
    vec3i coord
) -> void {
    if (pages_.size() == 0) {
        return;
    }
    for (int32 i = 0; i < 512; ++i) {
        const auto page = coord * 8 + offset_of(i);
        if (const auto* work = pages_.find(page)) {
            update_deadline_(page, work->deadline(), std::nullopt);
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
            schedule_(page, period ? now + (period - now % period) % period : now, one);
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

auto cell_schedule::retry_() -> void {
    completing_ = false;
    for (std::size_t i = 0; i < count_; ++i) {
        const auto& input = jobs_[i].input;
        schedule_(input.turn.page, input.turn.due, input.cells);
    }
}

auto cell_schedule::finish_(
    world_grid& grid, world_edit_batch& batch
) -> void {
    batch.moves.assign(moves_.begin(), moves_.end());
    for (std::size_t i = 0; i < count_; ++i) {
        const auto& job = jobs_[i];
        const auto page = job.input.turn.page;
        auto& current   = *pages_.find(page);
        if (job.result.blocked.any()) {
            if (current.blocked.none()) {
                blocked_.push_back(page);
            }
            current.blocked |= job.result.blocked;
        }
        if (job.result.deferred.any()) {
            schedule_(page, grid.world_->tick_count(), job.result.deferred);
        }
        if (current.turns.empty() && current.blocked.none()) {
            pages_.erase(page);
            mark_page(grid, page, false, batch);
        }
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
    for (const auto& move : moves_) {
        if (!edit->set_voxel(move.from, {}) || !edit->set_voxel(move.to, move.value) ||
            (move.state.bits != 0 && !edit->set_state(move.to, move.state))) {
            return false;
        }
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
    now_   = now;
    count_ = 0;
    while (deferred_ && count_ < settings.pages_per_tick) {
        const auto& [due, pages] = *turns_.begin();
        const page_turn turn{*pages.begin(), due};
        auto* work = pages_.find(turn.page);
        cell_activity cells;
        std::erase_if(work->turns, [&](const cell_due& slot) {
            if (slot.tick > now) {
                return false;
            }
            cells |= slot.cells;
            return true;
        });
        update_deadline_(turn.page, turn.due, work->deadline());
        if (!prepare_(grid, planner, turn, cells)) {
            retry_();
            snapshots_.clear();
            ++stats.retries;
            stats.ready_pages    = scheduled_;
            stats.deferred_pages = deferred_;
            return;
        }
    }
    if (count_ == 0) {
        stats.ready_pages    = scheduled_;
        stats.deferred_pages = deferred_;
        return;
    }
    task_group<cell_step_job*> group{
        executor, [](uint32, cell_step_job*& job) { simulate_cells(*job); }
    };
    bool complete = true;
    for (std::size_t i = 0; i < count_; ++i) {
        auto& job = jobs_[i];
        if (job.input.outside) {
            job.result.blocked = job.input.cells;
        } else if (group.submit(&job)) {
            ++stats.jobs;
            ++stats.pages;
        } else {
            complete = false;
            break;
        }
    }
    group.wait();
    snapshots_.clear();
    moves_.clear();
    if (complete) {
        for (std::size_t i = 0; i < count_; ++i) {
            auto& result = jobs_[i].result;
            for (const auto& move : result.moves) {
                if (grid.fixture_at(move.to).is_valid()) {
                    continue;
                }
                if (moves_.size() < settings.moves_per_tick) {
                    moves_.push_back(move);
                } else {
                    result.deferred.set(index_of(move.from));
                }
            }
        }
        complete = apply_(grid);
    }
    if (complete) {
        stats.moves += moves_.size();
    } else {
        retry_();
        ++stats.retries;
    }
    stats.ready_pages    = scheduled_;
    stats.deferred_pages = deferred_;
}

}  // namespace vw::ecs
