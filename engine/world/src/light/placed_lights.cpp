module vw.world;

import std;
import vw.core;

namespace vw::ecs {

auto placed_light_column(
    vec3i voxel
) -> vec2i {
    return {voxel.x >> 6, voxel.z >> 6};
}

auto placed_lights::drop_(
    entity owner, const placed_light& light
) -> void {
    const vec2i column = placed_light_column(light.at);
    if (const auto found = by_column_.find(column); found != by_column_.end()) {
        std::erase_if(found->second, [&](const entry& each) -> bool {
            return each.owner == owner;
        });
        if (found->second.empty()) {
            by_column_.erase(found);
        }
    }
}

auto placed_lights::place(
    entity owner, std::optional<placed_light> light
) -> void {
    if (light && light->level == 0) {
        light.reset();
    }

    const auto held = by_owner_.find(owner);
    if (held != by_owner_.end()) {
        if (light && light->at == held->second.at && light->level == held->second.level) {
            return;
        }
        drop_(owner, held->second);
        by_owner_.erase(held);
    }

    if (!light) {
        return;
    }

    by_owner_.emplace(owner, *light);
    const vec2i column = placed_light_column(light->at);
    by_column_[column].push_back({.owner = owner, .light = *light});
}

auto placed_lights::collect(
    vec2i column, std::vector<placed_light>& out
) const -> void {
    const auto found = by_column_.find(column);
    if (found == by_column_.end()) {
        return;
    }
    for (const entry& each : found->second) {
        out.push_back(each.light);
    }
}

}  // namespace vw::ecs
