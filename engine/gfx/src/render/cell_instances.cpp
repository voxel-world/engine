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
    std::span<const pending_cell_mesh> meshes,
    const occupancy_clipmap* occupancy
) -> void {
    shown_.clear();
    centers_.clear();
    const auto* grid      = world.system<ecs::world_grid_system>().grid();
    const auto& materials = world.catalog().materials;
    if (!grid || grid != grid_ ||
        (meshes.empty() && placed_.empty() && tracks_.empty() && grid->moving_cells().empty())) {
        return;
    }
    const auto units  = static_cast<float32>(grid->world_units_per_voxel());
    const auto center = [units](vec3i cell) { return (vec3f{cell} + vec3f{0.5F}) * units; };
    const auto emit   = [&](track& held, vec3f position, bool open_sky = false) {
        const auto glow = std::min(materials.get(held.value.material).glow, glow_max);
        shown_.push_back({
              .place = {position.x, position.y, position.z, units},
              .look =
                {static_cast<float32>(held.value.color.value),
                 static_cast<float32>(glow) / static_cast<float32>(glow_max),
                 static_cast<float32>(held.value.material.value),
                 static_cast<float32>(shown_code(held.state))},
              .previous = {held.previous.x, held.previous.y, held.previous.z, open_sky ? 1.0F : 0.0F},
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
        const auto it = std::ranges::lower_bound(
            meshes, chunk->get_entity(), std::less<>{}, &pending_cell_mesh::owner
        );
        const bool present = it != meshes.end() && it->owner == chunk->get_entity() &&
            it->simulated->test(cell.x & 63, cell.y & 63, cell.z & 63);
        return departure ? present && !it->separate : !present;
    };
    for (const auto& mesh : meshes) {
        if (!mesh.separate) {
            continue;
        }
        const auto* grid_cell = world.try_get<ecs::world_grid_component>(mesh.owner);
        const auto* transform = world.try_get<ecs::transform_component>(mesh.owner);
        if (!grid_cell || !grid_cell->volume || !transform) {
            continue;
        }
        const auto base = grid->cell_of(transform->get_position());
        const auto view = grid_cell->volume->stationary_voxels();
        for (int32 y = 0; y < ecs::chunk::size; ++y) {
            for (int32 z = 0; z < ecs::chunk::size; ++z) {
                for (uint64 row = mesh.simulated->row(y, z); row; row &= row - 1) {
                    const vec3i local{std::countr_zero(row), y, z};
                    const auto value = view.voxel_at(local);
                    if (value.is_empty() || !materials.simulated()[value.material.value]) {
                        continue;
                    }
                    const auto cell = base + local;
                    const auto at   = center(cell);
                    track held{
                        .key      = {},
                        .to       = cell,
                        .value    = value,
                        .state    = view.state_at(local),
                        .previous = at
                    };
                    emit(held, at);
                }
            }
        }
    }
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
    const auto tick     = world.tick_count();
    const auto fraction = world.into_tick();
    struct column {
        vec2i key{};
        ::vw::content::top_map_ptr tops;
    };
    std::array<column, 64> columns{};
    const auto moving = grid->moving_cells();
    for (uint32 i = 0; i < moving.size(); ++i) {
        const auto& grain = moving[i];
        const vec2i key{static_cast<int32>(grain.id), static_cast<int32>(grain.id >> 32)};
        uint32 slot = i;
        if (i >= tracks_.size() || tracks_[i].key != key) {
            if (const auto* found = slots_.find(key)) {
                slot = *found;
            } else {
                if (waiting(grain.origin, true)) {
                    if (!occupancy || !occupancy->awaiting_edit(grain.origin)) {
                        centers_.push_back(center(grain.origin));
                    }
                    continue;
                }
                slot                           = static_cast<uint32>(tracks_.size());
                *slots_.try_emplace(key).first = slot;
                tracks_.push_back({.key = key, .previous = center(grain.move.from)});
            }
        }
        auto& held           = tracks_[slot];
        held.current         = true;
        held.to              = grain.move.to;
        held.value           = grain.move.value;
        held.state           = grain.move.state;
        const auto period    = grain.next_tick - grain.tick;
        const float32 age    = static_cast<float32>(tick - std::min(tick, grain.tick)) + fraction;
        const float32 alpha  = std::min(1.0F, age / static_cast<float32>(period));
        const vec3f from     = center(grain.move.from);
        const vec3f position = from + (center(held.to) - from) * alpha;
        const vec2i here{held.to.x >> 6, held.to.z >> 6};
        auto& cached = columns[static_cast<std::size_t>((here.x & 7) + ((here.y & 7) << 3))];
        if (!cached.tops || cached.key != here) {
            cached.key  = here;
            cached.tops = grid->tops_of(here);
        }
        emit(
            held,
            position,
            cached.tops && held.to.y > cached.tops->at(held.to.x & 63, held.to.z & 63)
        );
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
