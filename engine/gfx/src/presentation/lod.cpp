module vw.gfx;

import std;
import vw.core;
import vw.world;
import vw.world.content;

namespace vw::gfx {
using namespace ::vw::ecs;

lod_system::lod_system(
    ecs::world& w
)
    : world_{&w} {
    w.registry().watch<lod_component>();
}

template <typename C>
    requires std::same_as<C, lod_component>
auto lod_system::on_add(
    entity e
) -> void {
    world_->registry().add(e, lod_level_component{});
}

template <typename C>
    requires std::same_as<C, lod_component>
auto lod_system::on_remove(
    entity e
) -> void {
    world_->registry().remove<lod_level_component>(e);
}

template void lod_system::on_add<lod_component>(entity);
template void lod_system::on_remove<lod_component>(entity);

auto lod_system::set_default_base_distance(
    float32 distance
) -> void {
    default_base_distance_ = std::max(distance, 0.0F);
    level_distance_        = geometric_ladder(default_base_distance_);
    settings_moved_        = true;
}

auto lod_system::get_default_base_distance() const -> float32 {
    return default_base_distance_;
}

auto lod_system::set_level_distance(
    uint32 level, float32 distance
) -> void {
    if (level == 0 || level >= level_distance_.size()) {
        return;
    }
    level_distance_[level] = std::max(distance, 0.0F);
    settings_moved_        = true;
}

auto lod_system::get_level_distances() const -> const level_distances& {
    return level_distance_;
}

auto lod_system::geometric_ladder(
    float32 base
) -> level_distances {
    level_distances out{};
    for (uint32 level = 1; level < out.size(); ++level) {
        out[level] =
            base * static_cast<float32>(::vw::content::lod_step_of(static_cast<int32>(level)));
    }
    return out;
}

auto lod_system::ladder_reaches_anything_() const -> bool {
    return std::ranges::any_of(level_distance_, [](float32 d) { return d > 0.0F; });
}

auto lod_system::set_forced_level(
    int32 level
) -> void {
    forced_level_   = level < 0 ? -1 : std::min(level, ::vw::content::lod_level_count - 1);
    settings_moved_ = true;
}

auto lod_system::get_forced_level() const -> int32 {
    return forced_level_;
}

auto lod_system::get_stats() const -> const lod_system_stats& {
    return stats_;
}

auto lod_system::levels_changed_this_frame() const -> std::span<const entity> {
    return changed_;
}

auto lod_system::pick_level(
    float32 distance, float32 base, uint32 current
) -> uint32 {
    const auto ladder = geometric_ladder(base);
    return pick_level(distance, ladder, current);
}

auto lod_system::pick_level(
    float32 distance, std::span<const float32> thresholds, uint32 current
) -> uint32 {
    if (thresholds.size() < 2) {
        return 0;
    }

    const auto top = static_cast<uint32>(thresholds.size()) - 1;

    uint32 level = std::min(current, top);

    while (level < top && thresholds[level + 1] > 0.0F && distance >= thresholds[level + 1]) {
        ++level;
    }
    while (level > 0 &&
           (thresholds[level] <= 0.0F || distance < thresholds[level] * hysteresis_release)) {
        --level;
    }

    return level;
}

auto lod_system::viewer_position_() const -> std::optional<vec3f> {
    std::optional<vec3f> found;

    world_->registry().for_each<world_view_component, transform_component>(
        [&found](entity, const world_view_component&, const transform_component& tc) {
            if (!found) {
                found = tc.get_position();
            }
        }
    );

    return found;
}

auto lod_system::update(
    float32
) -> void {
    stats_.raised  = 0;
    stats_.lowered = 0;
    stats_.pick_ms = 0.0F;

    auto& reg = world_->registry();
    if (!reg.requested<lod_component>().empty()) {
        reg.clear_requested<lod_component>();
        any_override_   = true;
        settings_moved_ = true;
    }

    const bool reaches = ladder_reaches_anything_();
    if (forced_level_ < 0 && !reaches && !any_override_) {
        stats_       = {};
        settled_eye_ = std::nullopt;
        last_eye_    = std::nullopt;
        return;
    }

    const auto viewer = viewer_position_();
    if (!viewer && forced_level_ < 0) {
        stats_       = {};
        settled_eye_ = std::nullopt;
        last_eye_    = std::nullopt;
        return;
    }

    const auto started = std::chrono::steady_clock::now();

    const vec3f eye = viewer.value_or(vec3f{});

    changed_.clear();

    constexpr float32 unbounded = std::numeric_limits<float32>::max();
    const auto level_one =
        [&]<bool whole, bool measured>(
            entity ent,
            const lod_component& lc,
            lod_level_component& mc,
            const transform_component& tc
        ) -> float32 {
        const bool overridden = lc.base_distance > 0.0F;
        if (forced_level_ < 0 && !overridden && !reaches) {
            return unbounded;
        }

        const vec3f at         = tc.get_position();
        const float32 dx       = at.x - eye.x;
        const float32 dz       = at.z - eye.z;
        const float32 distance = std::sqrt((dx * dx) + (dz * dz));

        const uint32 level = forced_level_ >= 0 ?
            static_cast<uint32>(forced_level_) :
            overridden ?
            pick_level(distance, lc.base_distance, mc.level) :
            pick_level(distance, level_distance_, mc.level);

        if constexpr (whole) {
            ++stats_.entities;
            ++stats_.at_level[level];
        } else if (level != mc.level) {
            --stats_.at_level[mc.level];
            ++stats_.at_level[level];
        }
        if (level != mc.level) {
            if (level > mc.level) {
                ++stats_.raised;
            } else {
                ++stats_.lowered;
            }
            mc.level = level;
            changed_.push_back(ent);
        }

        if constexpr (!measured) {
            return unbounded;
        } else {
            if (forced_level_ >= 0) {
                return unbounded;
            }
            const level_distances own =
                overridden ? geometric_ladder(lc.base_distance) : level_distance_;
            constexpr auto top = static_cast<uint32>(::vw::content::lod_level_count) - 1;
            const float32 up =
                level < top && own[level + 1] > 0.0F ? own[level + 1] - distance : unbounded;
            const float32 down =
                level > 0 ? distance - (own[level] * hysteresis_release) : unbounded;
            return std::min(up, down);
        }
    };

    const auto* levelled = reg.try_pool_of<lod_component>();
    const uint32 count   = levelled != nullptr ? levelled->size() : 0U;
    float32 drift        = unbounded;
    if (settled_eye_) {
        const float32 dx = eye.x - settled_eye_->x;
        const float32 dz = eye.z - settled_eye_->z;
        drift            = std::sqrt((dx * dx) + (dz * dz));
    }
    const bool still = last_eye_ && *last_eye_ == eye;
    last_eye_        = eye;

    if (settings_moved_ || count != settled_count_ || drift >= settled_margin_) {
        stats_ = {};
        if (still) {
            float32 margin = unbounded;
            reg.for_each<lod_component, lod_level_component, transform_component>(
                [&](entity ent,
                    const lod_component& lc,
                    lod_level_component& mc,
                    const transform_component& tc) {
                    margin = std::min(
                        margin, level_one.template operator()<true, true>(ent, lc, mc, tc)
                    );
                }
            );
            settled_eye_    = eye;
            settled_margin_ = margin;
        } else {
            reg.for_each<lod_component, lod_level_component, transform_component>(
                [&](entity ent,
                    const lod_component& lc,
                    lod_level_component& mc,
                    const transform_component& tc) {
                    static_cast<void>(level_one.template operator()<true, false>(ent, lc, mc, tc));
                }
            );
            settled_eye_    = std::nullopt;
            settled_margin_ = 0.0F;
        }
        settled_count_  = count;
        settings_moved_ = false;
    } else if (levelled != nullptr) {
        for (const entity ent : reg.changed<transform_component>()) {
            const auto* lc = levelled->get(ent);
            auto* mc       = lc != nullptr ? reg.try_get<lod_level_component>(ent) : nullptr;
            const auto* tc = mc != nullptr ? reg.try_get<transform_component>(ent) : nullptr;
            if (tc != nullptr) {
                settled_margin_ = std::min(
                    settled_margin_,
                    level_one.template operator()<false, true>(ent, *lc, *mc, *tc) - drift
                );
            }
        }
    }

    for (const entity ent : changed_) {
        reg.notify_changed<model_component>(ent);
    }

    world_->system<world_grid_system>().request_boundary_refresh(changed_);

    const auto elapsed = std::chrono::duration_cast<std::chrono::microseconds>(
        std::chrono::steady_clock::now() - started
    );
    stats_.pick_ms = static_cast<float32>(elapsed.count()) / 1000.0F;
}

}  // namespace vw::gfx
