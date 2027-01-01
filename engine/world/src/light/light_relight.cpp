module vw.world;

import std;

import vw.core;
import vw.world.content;
import :light.relight;
import :light.sky;

namespace vw::ecs {

namespace {

using ::vw::content::light_field;

constexpr std::array<vec3i, 6> sides{{
    {1, 0, 0},
    {-1, 0, 0},
    {0, 1, 0},
    {0, -1, 0},
    {0, 0, 1},
    {0, 0, -1},
}};

auto local_of(
    vec3i voxel
) -> vec3i {
    return {voxel.x & 63, voxel.y & 63, voxel.z & 63};
}

auto is_solid(
    const relight_place& place, vec3i voxel
) -> bool {
    return place.solid ||
        (place.voxels.valid() && !place.voxels.voxel_at(local_of(voxel)).is_empty());
}

auto sees_sky(
    const relight_place& place, vec3i voxel
) -> bool {
    return !place.solid && place.tops && voxel.y > place.tops->at(voxel.x & 63, voxel.z & 63);
}

auto level_of(
    const relight_place& place, vec3i voxel
) -> uint8 {
    if (place.field != nullptr) {
        return place.field->level_at(local_of(voxel));
    }
    return sees_sky(place, voxel) ? light_field::max_level : uint8{0};
}

}  // namespace

auto light_relight::note_span(
    vec3i low, vec3i high
) -> void {
    if (!scans_.empty()) {
        auto& last = scans_.back();
        if (last.cursor == last.low && last.high.z + 1 == low.z && last.low.x == low.x &&
            last.high.x == high.x && last.low.y == low.y && last.high.y == high.y) {
            last.high.z = high.z;
            return;
        }
    }
    scans_.push_back({.low = low, .high = high, .cursor = low});
}

auto light_relight::clear() -> void {
    scans_.clear();
    dimming_.clear();
    brightening_.clear();
    places_.clear();
    last_ = nullptr;
}

auto light_relight::place_of_(
    const finder& find, vec3i voxel
) -> relight_place* {
    const vec3i chunk{voxel.x >> 6, voxel.y >> 6, voxel.z >> 6};
    if (last_ != nullptr && chunk == last_chunk_) {
        return last_;
    }
    const auto [found, fresh] = places_.try_emplace(chunk);
    if (fresh) {
        found->second = find(chunk);
    }
    last_chunk_ = chunk;
    last_       = found->second ? &*found->second : nullptr;
    return last_;
}

auto light_relight::check_(
    const finder& find, vec3i voxel
) -> void {
    auto* place = place_of_(find, voxel);
    if (place == nullptr || place->field == nullptr) {
        return;
    }
    const relight_place& own = *place;
    const uint8 stored       = level_of(own, voxel);
    uint8 wanted             = 0;
    if (sees_sky(own, voxel)) {
        wanted = light_field::max_level;
    } else if (!is_solid(own, voxel)) {
        for (const vec3i side : sides) {
            if (const auto* near = place_of_(find, voxel + side)) {
                const uint8 there = level_of(*near, voxel + side);
                if (there > sky_falloff) {
                    wanted = std::max(wanted, static_cast<uint8>(there - sky_falloff));
                }
            }
        }
    }
    if (wanted > stored) {
        own.field->set(local_of(voxel), wanted);
        brightening_.push_back(voxel);
    } else if (wanted < stored) {
        own.field->set(local_of(voxel), 0);
        dimming_.push_back({.at = voxel, .level = stored});
    }
}

auto light_relight::dim_(
    const finder& find, uint32& consumed, uint32 budget
) -> void {
    while (!dimming_.empty() && consumed < budget) {
        ++consumed;
        const dimming gone = dimming_.front();
        dimming_.pop_front();
        for (const vec3i side : sides) {
            const vec3i next = gone.at + side;
            auto* place      = place_of_(find, next);
            if (place == nullptr) {
                continue;
            }
            const uint8 stored = level_of(*place, next);
            if (stored == 0) {
                continue;
            }
            if (stored >= gone.level || place->field == nullptr || sees_sky(*place, next)) {
                brightening_.push_back(next);
                continue;
            }
            place->field->set(local_of(next), 0);
            dimming_.push_back({.at = next, .level = stored});
        }
    }
}

auto light_relight::brighten_(
    const finder& find, uint32& consumed, uint32 budget
) -> void {
    if (!dimming_.empty()) {
        return;
    }
    while (!brightening_.empty() && consumed < budget) {
        ++consumed;
        const vec3i from = brightening_.front();
        brightening_.pop_front();
        const auto* source = place_of_(find, from);
        const uint8 level  = source != nullptr ? level_of(*source, from) : uint8{0};
        if (level <= sky_falloff) {
            continue;
        }
        const auto carried = static_cast<uint8>(level - sky_falloff);
        for (const vec3i side : sides) {
            const vec3i next = from + side;
            auto* place      = place_of_(find, next);
            if (place == nullptr || place->field == nullptr || level_of(*place, next) >= carried ||
                is_solid(*place, next)) {
                continue;
            }
            place->field->set(local_of(next), carried);
            brightening_.push_back(next);
        }
    }
}

auto light_relight::run(
    const finder& find, const light_settings& settings
) -> uint32 {
    const uint32 budget = std::max(settings.voxels_per_tick, 1U);
    uint32 consumed     = 0;
    while (backlog() > 0 && consumed < budget) {
        while (!scans_.empty() && dimming_.empty() && brightening_.empty() && consumed < budget) {
            scan& current = scans_.front();
            bool done     = false;
            while (!done && consumed < budget) {
                ++consumed;
                check_(find, current.cursor);
                if (++current.cursor.x > current.high.x) {
                    current.cursor.x = current.low.x;
                    if (++current.cursor.y > current.high.y) {
                        current.cursor.y = current.low.y;
                        done             = ++current.cursor.z > current.high.z;
                    }
                }
            }
            if (done) {
                scans_.pop_front();
            }
        }
        dim_(find, consumed, budget);
        brighten_(find, consumed, budget);
    }
    for (auto& [chunk, place] : places_) {
        if (place && place->field != nullptr) {
            place->field->settle();
        }
    }
    places_.clear();
    last_ = nullptr;
    return consumed;
}

}  // namespace vw::ecs
