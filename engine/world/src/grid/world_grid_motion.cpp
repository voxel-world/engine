module vw.world;

import std;
import vw.core;
import vw.world.content;

namespace vw::ecs {

namespace {

auto chunk_of(
    vec3i at
) -> vec3i {
    return {at.x >> 6, at.y >> 6, at.z >> 6};
}

auto local_cell(
    vec3i at
) -> vec3i {
    return {at.x & 63, at.y & 63, at.z & 63};
}

}  // namespace

auto world_grid::erase_motion_(
    uint32 slot
) -> void {
    const auto cell = moving_[slot].move.to;
    moving_slots_.erase(cell);
    --motion_regions_.find(chunk_of(cell))->count;
    if (slot != moving_.size() - 1) {
        moving_[slot]                              = moving_.back();
        *moving_slots_.find(moving_[slot].move.to) = slot;
    }
    moving_.pop_back();
}

auto world_grid::settle_motion_(
    vec3i at, world_edit_batch& batch
) -> void {
    const auto* slot = moving_slots_.find(at);
    if (!slot) {
        return;
    }
    const auto coord = chunk_of(at);
    auto& region     = *motion_regions_.find(coord);
    if (!region.settled && !std::ranges::contains(batch.chunks, coord, &chunk_delta::coord)) {
        batch.chunks.push_back({.coord = coord});
    }
    region.dirty   = true;
    region.settled = true;
    region.surface.push_back(at);
    erase_motion_(*slot);
}

auto world_grid::forget_motion_(
    vec3i coord
) -> void {
    if (!motion_regions_.contains(coord)) {
        return;
    }
    auto* tops = edit_tops({coord.x, coord.z});
    for (uint32 i = 0; i < moving_.size();) {
        const auto at = moving_[i].move.to;
        if (chunk_of(at) == coord) {
            if (tops && at.y > tops->at(at.x & 63, at.z & 63)) {
                tops->set(at.x & 63, at.z & 63, at.y);
            }
            erase_motion_(i);
        } else {
            ++i;
        }
    }
    if (tops) {
        tops->settle();
    }
    motion_regions_.erase(coord);
    get_chunk(coord)->get_volume()->set_stationary({}, 0);
}

auto world_grid::update_motion_(
    world_edit_batch& batch
) -> void {
    if (motion_regions_.size() == 0 && batch.moves.empty()) {
        return;
    }
    for (const auto& move : batch.moves) {
        const auto from = chunk_of(move.from);
        const auto to   = chunk_of(move.to);
        uint32 slot;
        if (const auto* current = moving_slots_.find(move.from)) {
            slot = *current;
            moving_slots_.erase(move.from);
            if (from != to) {
                --motion_regions_.find(from)->count;
                ++motion_regions_.try_emplace(to).first->count;
            }
            moving_[slot].move = move;
            moving_[slot].tick = batch.tick;
        } else {
            slot = static_cast<uint32>(moving_.size());
            moving_.push_back({move, batch.tick, next_motion_++, move.from, 0});
            auto& departure = *motion_regions_.try_emplace(from).first;
            departure.dirty = true;
            departure.surface.push_back(move.from);
            ++motion_regions_.try_emplace(to).first->count;
        }
        moving_[slot].next_tick                   = cells_.next_tick(move.to);
        *moving_slots_.try_emplace(move.to).first = slot;
    }
    if (batch.moves.empty()) {
        for (const auto& change : batch.cells) {
            if (auto* region = motion_regions_.find(chunk_of(change.cell))) {
                if (const auto* slot = moving_slots_.find(change.cell)) {
                    auto& move = moving_[*slot].move;
                    if (!change.after.is_empty() && change.after.material == move.value.material) {
                        move.value = change.after;
                        move.state = change.after_state;
                        continue;
                    }
                    region->settled |= !change.after.is_empty();
                    erase_motion_(*slot);
                }
                region->dirty = true;
            }
        }
    }
    bool rebuild = false;
    for (auto& change : batch.chunks) {
        auto* region = motion_regions_.find(change.coord);
        if (!region) {
            continue;
        }
        change.settled = region->settled;
        change.surface_cells.swap(region->surface);
        auto& volume = *get_chunk(change.coord)->get_volume();
        if (!region->count) {
            volume.set_stationary({}, 0);
            continue;
        }
        if (!region->dirty && volume.stationary_snapshot()) {
            change.motion_only = true;
            continue;
        }
        const auto live  = volume.read_voxels();
        const bool patch = !change.surface_cells.empty() && region->draft &&
            region->draft == volume.stationary_snapshot();
        if (patch) {
            volume.set_stationary({}, 0);
        }
        if (!patch || region->draft.use_count() != 1) {
            auto draft = ::vw::content::copy_draft(patch ? region->draft->read() : live);
            if (!draft) {
                std::terminate();
            }
            region->draft = std::make_shared<::vw::content::model_draft>(std::move(*draft));
        }
        if (patch) {
            for (const auto cell : change.surface_cells) {
                const auto local = local_cell(cell);
                const auto value = live.voxel_at(local);
                if (!region->draft->set_voxel(local, value) ||
                    (!value.is_empty() && !region->draft->set_state(local, live.state_at(local)))) {
                    std::terminate();
                }
            }
        } else {
            region->rebuild = true;
            rebuild         = true;
        }
    }
    if (rebuild) {
        for (const auto& grain : moving_) {
            const auto at = grain.move.to;
            auto& region  = *motion_regions_.find(chunk_of(at));
            if (region.rebuild && !region.draft->set_voxel(local_cell(at), {})) {
                std::terminate();
            }
        }
    }
    for (const auto& change : batch.chunks) {
        auto* region = motion_regions_.find(change.coord);
        if (region && region->count && !change.motion_only) {
            get_chunk(change.coord)
                ->get_volume()
                ->set_stationary(region->draft, (uint64{1} << 63) | (edit_serial() + 1));
            region->rebuild = false;
        }
    }
    for (const auto& change : batch.chunks) {
        auto* region = motion_regions_.find(change.coord);
        if (!region) {
            continue;
        }
        if (region->settled) {
            redraw_chunk_(change.coord);
            for (const auto face : spatial::cube::faces) {
                renew_seam_(
                    change.coord + spatial::cube::normal_offset(face), spatial::cube::opposite(face)
                );
            }
        }
        region->dirty   = false;
        region->settled = false;
        if (region->count == 0) {
            motion_regions_.erase(change.coord);
        }
    }
}

}  // namespace vw::ecs
