module vw.gfx;

import std;
import vw.core;
import vw.world;
import vw.world.content;

namespace vw::gfx {
namespace {

auto cell_key(
    vec3i at
) -> std::tuple<int32, int32, int32> {
    return {at.x, at.y, at.z};
}

}  // namespace

auto cell_instances::track_edits(
    const ecs::world& world
) -> void {
    const auto* grid = world.system<ecs::world_grid_system>().grid();
    if (grid != grid_) {
        grid_      = grid;
        seen_edit_ = 0;
        placed_.clear();
        tracks_.clear();
        slots_ = {};
    }
    if (!grid) {
        return;
    }
    const auto& materials = world.catalog().materials;
    if (seen_edit_ != grid->edit_serial()) {
        const auto before = placed_.size();
        if (!grid->edits_since(seen_edit_)) {
            seen_edit_ = grid->edit_serial();
            while (seen_edit_ && grid->edits_since(seen_edit_ - 1)) {
                --seen_edit_;
            }
        }
        if (const auto edits = grid->edits_since(seen_edit_)) {
            for (const auto& batch : *edits) {
                if (!batch.moves.empty()) {
                    continue;
                }
                for (const auto& change : batch.cells) {
                    if (change.before.is_empty() && !change.after.is_empty() &&
                        materials.simulated()[change.after.material.value]) {
                        placed_.push_back(change.cell);
                    }
                }
            }
        }
        if (placed_.size() != before) {
            std::ranges::sort(placed_, {}, cell_key);
            placed_.erase(std::unique(placed_.begin(), placed_.end()), placed_.end());
        }
    }
    seen_edit_ = grid->edit_serial();
}

auto cell_instances::update(
    const ecs::world& world,
    std::span<const ecs::entity> pending,
    const combined_buffer_pool* pool,
    const occupancy_clipmap* occupancy
) -> void {
    shown_.clear();
    centers_.clear();
    const auto* grid      = world.system<ecs::world_grid_system>().grid();
    const auto& materials = world.catalog().materials;
    if (!grid || grid != grid_ ||
        (placed_.empty() && tracks_.empty() && grid->moving_cells().empty())) {
        return;
    }
    const auto units  = static_cast<float32>(grid->world_units_per_voxel());
    const auto center = [units](vec3i cell) { return (vec3f{cell} + vec3f{0.5F}) * units; };
    const auto emit   = [&](track& held, vec3f position) {
        const auto glow = std::min(materials.get(held.value.material).glow, glow_max);
        shown_.push_back({
              .place = {position.x, position.y, position.z, units},
              .look =
                {static_cast<float32>(held.value.color.value),
                 static_cast<float32>(glow) / static_cast<float32>(glow_max),
                 static_cast<float32>(held.value.material.value),
                 static_cast<float32>(shown_code(held.state))},
              .previous = {held.previous.x, held.previous.y, held.previous.z, 0.0F},
        });
        held.previous = position;
    };
    const ecs::world_read_context read{*grid};
    const auto waiting = [&](vec3i cell, bool departure) {
        if (pending.empty()) {
            return false;
        }
        const auto* chunk = read.find_chunk({cell.x >> 6, cell.y >> 6, cell.z >> 6});
        if (!chunk || !std::binary_search(pending.begin(), pending.end(), chunk->get_entity())) {
            return false;
        }
        return !pool || pool->shows_cell(chunk->get_entity(), cell) == departure;
    };
    std::erase_if(placed_, [&](vec3i cell) {
        const bool mesh_pending = waiting(cell, false);
        const bool rays_pending = occupancy && occupancy->awaiting_edit(cell);
        const auto* chunk       = read.find_chunk({cell.x >> 6, cell.y >> 6, cell.z >> 6});
        if (!chunk || (!mesh_pending && !rays_pending)) {
            return true;
        }
        const auto view = chunk->get_volume()->stationary_voxels();
        const vec3i local{cell.x & 63, cell.y & 63, cell.z & 63};
        const auto value = view.voxel_at(local);
        if (value.is_empty() || !materials.simulated()[value.material.value]) {
            return true;
        }
        const auto at = center(cell);
        track held{
            .key = {}, .to = cell, .value = value, .state = view.state_at(local), .previous = at
        };
        if (mesh_pending) {
            emit(held, at);
        }
        if (rays_pending) {
            centers_.push_back(at);
        }
        return false;
    });
    const auto tick = world.tick_count();
    for (const auto& grain : grid->moving_cells()) {
        const vec2i key{static_cast<int32>(grain.id), static_cast<int32>(grain.id >> 32)};
        auto* slot = slots_.find(key);
        if (!slot) {
            if (waiting(grain.origin, true)) {
                if (!occupancy || !occupancy->awaiting_edit(grain.origin)) {
                    centers_.push_back(center(grain.origin));
                }
                continue;
            }
            slot  = slots_.try_emplace(key).first;
            *slot = static_cast<uint32>(tracks_.size());
            tracks_.push_back({.key = key, .previous = center(grain.move.from)});
        }
        auto& held        = tracks_[*slot];
        held.current      = true;
        held.to           = grain.move.to;
        held.value        = grain.move.value;
        held.state        = grain.move.state;
        const auto period = materials.get(held.value.material).physics.period_ticks;
        const float32 age =
            static_cast<float32>(tick - std::min(tick, grain.tick)) + world.into_tick();
        const float32 alpha  = std::min(1.0F, age / static_cast<float32>(period));
        const vec3f from     = center(grain.move.from);
        const vec3f position = from + (center(held.to) - from) * alpha;
        emit(held, position);
        centers_.push_back(position);
    }
    for (uint32 i = 0; i < tracks_.size();) {
        auto& held = tracks_[i];
        if (held.current) {
            held.current = false;
            ++i;
        } else {
            const bool mesh_pending = waiting(held.to, false);
            const bool rays_pending = occupancy && occupancy->awaiting_edit(held.to);
            if ((mesh_pending || rays_pending) && read.matter_at(held.to) == held.value &&
                !std::ranges::binary_search(placed_, cell_key(held.to), {}, cell_key)) {
                if (mesh_pending) {
                    emit(held, center(held.to));
                }
                if (rays_pending) {
                    centers_.push_back(center(held.to));
                }
                ++i;
                continue;
            }
            slots_.erase(held.key);
            if (i != tracks_.size() - 1) {
                held                   = tracks_.back();
                *slots_.find(held.key) = i;
            }
            tracks_.pop_back();
        }
    }
}

}  // namespace vw::gfx
