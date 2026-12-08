module vw.world;

import std;
import vw.core;

namespace vw::ecs {

auto light_seed_column(
    vec3i voxel
) -> vec2i {
    return {voxel.x >> 6, voxel.z >> 6};
}

auto light_seeds::bump_(
    vec2i column
) -> void {
    serials_[column] = next_serial_++;
}

auto light_seeds::drop_(
    entity owner, const light_seed& seed
) -> void {
    const vec2i column = light_seed_column(seed.at);
    if (const auto found = by_column_.find(column); found != by_column_.end()) {
        std::erase_if(found->second, [&](const entry& each) -> bool {
            return each.owner == owner;
        });
        if (found->second.empty()) {
            by_column_.erase(found);
        }
    }
    bump_(column);
    changed_.push_back(seed.at);
}

auto light_seeds::place(
    entity owner, std::optional<light_seed> seed
) -> void {
    if (seed && seed->level == 0) {
        seed.reset();
    }

    const auto held = by_owner_.find(owner);
    if (held != by_owner_.end()) {
        if (seed && seed->at == held->second.at && seed->level == held->second.level) {
            return;
        }
        drop_(owner, held->second);
        by_owner_.erase(held);
    }

    if (!seed) {
        return;
    }

    by_owner_.emplace(owner, *seed);
    const vec2i column = light_seed_column(seed->at);
    by_column_[column].push_back({.owner = owner, .seed = *seed});
    bump_(column);
    changed_.push_back(seed->at);
}

auto light_seeds::level_at(
    vec3i voxel
) const -> uint8 {
    const auto found = by_column_.find(light_seed_column(voxel));
    if (found == by_column_.end()) {
        return 0;
    }
    uint8 level = 0;
    for (const entry& each : found->second) {
        if (each.seed.at == voxel) {
            level = std::max(level, each.seed.level);
        }
    }
    return level;
}

auto light_seeds::collect(
    vec2i column, vec3i origin, std::vector<light_seed>& out
) const -> void {
    const auto found = by_column_.find(column);
    if (found == by_column_.end()) {
        return;
    }
    for (const entry& each : found->second) {
        out.push_back({.at = each.seed.at - origin, .level = each.seed.level});
    }
}

auto light_seeds::serial(
    vec2i column
) const -> uint64 {
    const auto found = serials_.find(column);
    return found != serials_.end() ? found->second : uint64{0};
}

auto light_seeds::take_changes(
    std::vector<vec3i>& out
) -> void {
    out.insert(out.end(), changed_.begin(), changed_.end());
    changed_.clear();
}

}  // namespace vw::ecs
