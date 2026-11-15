module vw.world;

import std;
import vw.core;
import vw.world.content;

namespace vw::ecs {

namespace detail {
constexpr log::log_category animation_system_lc{"animation_system"};
}  // namespace detail

animation_system::animation_system(
    world& w
)
    : world_(&w) {
    w.registry().watch<animation_player_component>();
}

auto animation_system::suspend_(
    std::span<const entity> members
) -> void {
    std::vector<entity> sorted{members.begin(), members.end()};
    std::ranges::sort(sorted, [](entity left, entity right) { return left < right; });
    for (const entity ent : members) {
        remove_active_entity(ent);
    }
    std::erase_if(entities_with_fired_events_, [&](entity ent) {
        return std::binary_search(sorted.begin(), sorted.end(), ent);
    });
}

auto animation_system::resume_(
    std::span<const entity> members
) -> void {
    auto& reg = world_->registry();
    for (const entity ent : members) {
        const auto* playing = reg.try_get<animation_player_component>(ent);
        if (playing != nullptr && playing->is_any_playing()) {
            add_active_entity(ent);
        }
        if (auto* events = reg.try_get<animation_events_component>(ent)) {
            events->fired.clear();
        }
    }
}

template <typename C>
    requires std::same_as<C, animation_player_component>
auto animation_system::on_add(
    entity e
) -> void {
    world_->registry().add(e, animation_events_component{});
}

template <typename C>
    requires std::same_as<C, animation_player_component>
auto animation_system::on_remove(
    entity e
) -> void {
    world_->registry().remove<animation_events_component>(e);
}

template void animation_system::on_add<animation_player_component>(entity);
template void animation_system::on_remove<animation_player_component>(entity);

auto animation_system::get_target_fps() const -> float32 {
    return 1.0f / target_frame_time_;
}

auto animation_system::set_target_fps(
    float32 fps
) -> void {
    target_frame_time_ = 1.0f / fps;
}

auto animation_system::update(
    float32 delta_time
) -> void {
    clear_fired_events_();

    auto& requests = world_->registry();
    for (const entity ent : requests.requested<animation_player_component>()) {
        const auto* playing = requests.try_get<animation_player_component>(ent);
        if (playing != nullptr && playing->is_any_playing()) {
            add_active_entity(ent);
        }
    }
    requests.clear_requested<animation_player_component>();

    accumulated_delta_time_ += delta_time;

    uint32 steps = 0;
    while (accumulated_delta_time_ >= target_frame_time_ && steps < max_steps_per_update_) {
        accumulated_delta_time_ -= target_frame_time_;
        ++steps;
    }
    if (steps == 0) {
        return;
    }
    accumulated_delta_time_ = std::min(accumulated_delta_time_, target_frame_time_);

    to_remove_.clear();

    auto& reg = world_->registry();
    for (entity ent : active_entities_) {
        auto* playing = reg.try_get<animation_player_component>(ent);
        if (playing == nullptr) {
            to_remove_.push_back(ent);
            continue;
        }

        auto& anim_comp = *playing;

        for (uint32 step = 0; step < steps; ++step) {
            advance_layers(
                ent, anim_comp, target_frame_time_ * std::max(anim_comp.time_scale, 0.0f)
            );
            if (!anim_comp.is_any_playing()) {
                break;
            }
        }
        apply_animation(ent, anim_comp);

        if (!anim_comp.is_any_playing()) {
            to_remove_.push_back(ent);
        }
    }

    for (entity ent : to_remove_) {
        remove_active_entity(ent);
    }
}

auto animation_system::add_active_entity(
    entity root_ent
) -> void {
    auto [it, inserted] = active_entities_.insert(root_ent);

    if (inserted) {
        build_and_cache_target_map(root_ent);
    }

    warn_unknown_targets_(root_ent);
}

auto animation_system::remove_active_entity(
    entity root_ent
) -> void {
    active_entities_.erase(root_ent);
    target_maps_.erase(root_ent);
    warned_targets_.erase(root_ent);
    forget_binding_(root_ent);
}

auto animation_system::build_and_cache_target_map(
    entity root_ent
) -> void {
    target_maps_[root_ent] = collect_target_map_(root_ent);
    forget_binding_(root_ent);

    warned_targets_.erase(root_ent);
}

auto animation_system::collect_target_list_(
    entity root_ent
) const -> std::vector<std::pair<std::string, entity>> {
    std::vector<std::pair<std::string, entity>> targets;

    std::deque<entity> to_visit;
    to_visit.push_back(root_ent);

    auto& reg = world_->registry();
    while (!to_visit.empty()) {
        entity current = to_visit.front();
        to_visit.pop_front();

        if (reg.has<animation_target_component>(current)) {
            const auto& target_comp = reg.get<animation_target_component>(current);
            targets.emplace_back(target_comp.name, current);
        }

        if (reg.has<hierarchy_component>(current)) {
            const auto& hierarchy = reg.get<hierarchy_component>(current);
            for (entity child : hierarchy.children) {
                to_visit.push_back(child);
            }
        }
    }

    return targets;
}

auto animation_system::collect_target_map_(
    entity root_ent
) const -> std::unordered_map<std::string, entity> {
    std::unordered_map<std::string, entity> target_map;
    for (auto& [name, ent] : collect_target_list_(root_ent)) {
        target_map[name] = ent;
    }
    return target_map;
}

auto animation_system::collect_targets(
    entity root_ent
) const -> std::vector<std::string> {
    std::vector<std::string> names;
    for (auto& [name, ent] : collect_target_list_(root_ent)) {
        names.push_back(std::move(name));
    }
    return names;
}

auto animation_system::check_clip(
    entity root_ent, const ::vw::content::animation_clip& clip
) const -> rig_report {
    rig_report report;
    report.clip_rig = clip.get_rig();

    auto& reg = world_->registry();
    if (reg.has<rig_component>(root_ent)) {
        report.rig = reg.get<rig_component>(root_ent).name;
    }

    const auto targets = collect_target_map_(root_ent);
    for (const auto& track : clip.get_tracks()) {
        if (!targets.contains(track.get_target_name())) {
            report.unknown_targets.push_back(track.get_target_name());
        }
    }

    return report;
}

auto animation_system::warn_unknown_targets_(
    entity root_ent
) -> void {
    const auto* target_map = get_cached_target_map(root_ent);
    if (target_map == nullptr) {
        return;
    }

    auto& reg = world_->registry();
    if (!reg.has<animation_player_component>(root_ent)) {
        return;
    }

    const auto& player = reg.get<animation_player_component>(root_ent);
    auto& warned       = warned_targets_[root_ent];

    for (std::size_t i = 0; i < player.layer_count(); ++i) {
        const auto& clip = player.layer(i).clip;
        if (!clip) {
            continue;
        }

        for (const auto& track : clip->get_tracks()) {
            const auto& name = track.get_target_name();
            if (target_map->contains(name) || !warned.insert(name).second) {
                continue;
            }

            log::warn(
                detail::animation_system_lc,
                "clip '{}' animates target '{}', which this rig has no node for",
                clip->get_name(),
                name
            );
        }
    }
}

auto animation_system::get_cached_target_map(
    entity root_ent
) const -> const std::unordered_map<std::string, entity>* {
    auto it = target_maps_.find(root_ent);
    if (it != target_maps_.end()) {
        return &it->second;
    }
    return nullptr;
}

auto animation_system::bind_(
    entity root_ent,
    const ::vw::content::animation_layer& base,
    const std::unordered_map<std::string, entity>& target_map
) -> const clip_binding& {
    if (root_ent.index >= binding_of_entity_.size()) {
        binding_of_entity_.resize(static_cast<std::size_t>(root_ent.index) + 1, no_binding);
    }
    uint32& at = binding_of_entity_[root_ent.index];
    if (at == no_binding) {
        if (free_bindings_.empty()) {
            at = static_cast<uint32>(bindings_.size());
            bindings_.emplace_back();
        } else {
            at = free_bindings_.back();
            free_bindings_.pop_back();
        }
        bindings_[at] = {.root = root_ent};
    }
    clip_binding& bound = bindings_[at];

    const auto target_of = [&](const std::string& name) -> entity {
        const auto it = target_map.find(name);
        return it != target_map.end() ? it->second : invalid_entity;
    };

    const ::vw::content::animation_clip* prev = base.blend_prev_clip.get();
    const uint64 prev_revision                = prev != nullptr ? prev->revision() : 0;
    const bool clip_moved = bound.root != root_ent || bound.clip != base.clip.get() ||
        bound.clip_revision != base.clip->revision();
    const bool prev_moved =
        clip_moved || bound.prev != prev || bound.prev_revision != prev_revision;

    if (clip_moved) {
        bound.root          = root_ent;
        bound.clip          = base.clip.get();
        bound.clip_revision = base.clip->revision();
        bound.targets.clear();
        for (const auto& track : base.clip->get_tracks()) {
            bound.targets.push_back(target_of(track.get_target_name()));
        }
    }
    if (prev_moved) {
        bound.prev          = prev;
        bound.prev_revision = prev_revision;
        bound.prev_tracks.clear();
        bound.prev_targets.clear();
        for (const auto& track : base.clip->get_tracks()) {
            bound.prev_tracks.push_back(
                prev != nullptr ? prev->get_track(track.get_target_name()) : nullptr
            );
        }
        if (prev != nullptr) {
            for (const auto& track : prev->get_tracks()) {
                bound.prev_targets.push_back(target_of(track.get_target_name()));
            }
        }
    }
    return bound;
}

auto animation_system::forget_binding_(
    entity root_ent
) -> void {
    if (root_ent.index >= binding_of_entity_.size()) {
        return;
    }
    uint32& at = binding_of_entity_[root_ent.index];
    if (at != no_binding) {
        bindings_[at] = {};
        free_bindings_.push_back(at);
        at = no_binding;
    }
}

auto animation_system::update_layer_time(
    ::vw::content::animation_layer& layer, float32 delta_time
) -> void {
    ::vw::content::advance_layer_time(layer, delta_time, crossed_events_);
}

auto animation_system::clear_fired_events_() -> void {
    auto& reg = world_->registry();
    for (const entity ent : entities_with_fired_events_) {
        if (auto* events = reg.try_get<animation_events_component>(ent)) {
            events->fired.clear();
        }
    }
    entities_with_fired_events_.clear();
}

auto animation_system::collect_fired_events_(
    entity ent, animation_player_component& anim_comp, std::size_t layer_index
) -> void {
    if (crossed_events_.empty()) {
        return;
    }

    auto& fired = world_->registry().get<animation_events_component>(ent).fired;
    if (fired.empty()) {
        entities_with_fired_events_.push_back(ent);
    }

    const auto& clip_name = anim_comp.layers[layer_index].clip->get_name();
    for (const auto* event : crossed_events_) {
        fired.push_back({
            .layer   = layer_index,
            .clip    = clip_name,
            .name    = event->name,
            .payload = event->payload,
        });
    }
    crossed_events_.clear();
}

auto animation_system::process_layer(
    ::vw::content::animation_layer& layer, float32 delta_time, bool is_base
) -> void {
    if (!layer.clip) {
        return;
    }

    if (layer.blend_transition.duration > 0.0f &&
        layer.blend_elapsed < layer.blend_transition.duration) {
        layer.blend_elapsed += delta_time;

        if (layer.blend_prev_clip) {
            layer.blend_prev_time +=
                delta_time * layer.blend_prev_playback_speed * layer.blend_prev_direction;
            float32 prev_duration = layer.blend_prev_clip->get_duration();
            if (layer.blend_prev_time > prev_duration) {
                layer.blend_prev_time = prev_duration;
            } else if (layer.blend_prev_time < 0.0f) {
                layer.blend_prev_time = 0.0f;
            }
        }

        if (layer.blend_elapsed >= layer.blend_transition.duration) {
            layer.blend_prev_clip  = nullptr;
            layer.blend_elapsed    = 0.0f;
            layer.blend_transition = {};
            layer.blend_snapshot.clear();
        }
    }

    if (layer.fade_is_out) {
        layer.fade_elapsed += delta_time;
        if (layer.fade_out.duration > 0.0f && layer.fade_elapsed < layer.fade_out.duration) {
            float32 t = layer.fade_elapsed / layer.fade_out.duration;
            t         = math::apply_easing_bezier(
                t, layer.fade_out.interp, layer.fade_out.tangent_in, layer.fade_out.tangent_out
            );
            layer.fade_influence = 1.0f - t;
        } else {
            layer.fade_influence = 0.0f;
            layer.fade_is_out    = false;
            layer.state          = ::vw::content::animation_state::stopped;
        }
        if (layer.state == ::vw::content::animation_state::playing) {
            update_layer_time(layer, delta_time);
        }
        return;
    }

    if (layer.state != ::vw::content::animation_state::playing) {
        return;
    }

    if (!is_base && layer.fade_influence < 1.0f) {
        if (layer.fade_in.duration > 0.0f) {
            layer.fade_elapsed += delta_time;
            if (layer.fade_elapsed < layer.fade_in.duration) {
                float32 t = layer.fade_elapsed / layer.fade_in.duration;
                t         = math::apply_easing_bezier(
                    t, layer.fade_in.interp, layer.fade_in.tangent_in, layer.fade_in.tangent_out
                );
                layer.fade_influence = t;
            } else {
                layer.fade_influence = 1.0f;
            }
        } else {
            layer.fade_influence = 1.0f;
        }
    }

    update_layer_time(layer, delta_time);

    if (!is_base && layer.state == ::vw::content::animation_state::stopped) {
        if (layer.fade_out.duration > 0.0f) {
            layer.fade_is_out  = true;
            layer.fade_elapsed = 0.0f;
        } else {
            layer.fade_influence = 0.0f;
        }
    }
}

auto animation_system::compute_layer_transform(
    const ::vw::content::animation_layer& layer,
    const std::string& target_name,
    const transform& rest
) const -> std::optional<transform> {
    if (!layer.clip) {
        return std::nullopt;
    }

    const auto* track = layer.clip->get_track(target_name);
    if (!track) {
        return std::nullopt;
    }

    const auto* prev_track =
        layer.blend_prev_clip ? layer.blend_prev_clip->get_track(target_name) : nullptr;
    return compute_track_transform(layer, *track, target_name, rest, prev_track);
}

auto animation_system::compute_track_transform(
    const ::vw::content::animation_layer& layer,
    const ::vw::content::animation_track& track,
    const std::string& target_name,
    const transform& rest,
    const ::vw::content::animation_track* prev_track
) const -> std::optional<transform> {
    auto transform_result = track.get_transform(layer.time);
    if (!transform_result) {
        return std::nullopt;
    }

    transform t = merge_with_rest(*transform_result, track, rest);

    bool is_blending = layer.blend_transition.duration > 0.0f &&
        (layer.blend_prev_clip || !layer.blend_snapshot.empty());
    if (is_blending) {
        float32 blend_factor =
            math::clamp(layer.blend_elapsed / layer.blend_transition.duration, 0.0f, 1.0f);
        blend_factor = math::apply_easing_bezier(
            blend_factor,
            layer.blend_transition.interp,
            layer.blend_transition.tangent_in,
            layer.blend_transition.tangent_out
        );

        auto snapshot_it = layer.blend_snapshot.find(target_name);
        if (snapshot_it != layer.blend_snapshot.end()) {
            t = math::lerp(snapshot_it->second, t, blend_factor);
        } else if (layer.blend_prev_clip) {
            if (prev_track) {
                auto prev_result = prev_track->get_transform(layer.blend_prev_time);
                if (prev_result) {
                    transform prev_merged = merge_with_rest(*prev_result, *prev_track, rest);
                    t                     = math::lerp(prev_merged, t, blend_factor);
                }
            }
        }
    }

    return t;
}

auto animation_system::advance_layers(
    entity ent, animation_player_component& anim_comp, float32 delta_time
) -> void {
    for (std::size_t i = 0; i < anim_comp.layers.size(); ++i) {
        crossed_events_.clear();
        process_layer(anim_comp.layers[i], delta_time, i == 0);
        collect_fired_events_(ent, anim_comp, i);
    }
}

auto animation_system::apply_animation(
    entity root_ent, const animation_player_component& anim_comp
) -> void {
    const auto* target_map = get_cached_target_map(root_ent);
    if (!target_map) {
        return;
    }

    auto& reg = world_->registry();

    const auto target_of = [&](const std::string& name) -> entity {
        const auto it = target_map->find(name);
        return it != target_map->end() ? it->second : invalid_entity;
    };

    const auto rest_of = [&](entity target) -> transform {
        if (!target.is_valid()) {
            return {};
        }

        const auto* comp = reg.try_get<animation_target_component>(target);
        return comp != nullptr ? comp->rest : transform{};
    };

    auto& final_transforms = final_transforms_;
    final_transforms.clear();

    constexpr uint32 no_slot = std::numeric_limits<uint32>::max();

    const auto slot_of = [&](entity target) -> transform* {
        if (target.index >= slot_by_entity_.size()) {
            return nullptr;
        }

        const auto slot = slot_by_entity_[target.index];
        if (slot >= final_transforms.size()) {
            return nullptr;
        }

        auto& [ent, value] = final_transforms[slot];
        return ent == target ? &value : nullptr;
    };

    const auto add_slot = [&](entity target, const transform& value) {
        if (target.index >= slot_by_entity_.size()) {
            slot_by_entity_.resize(static_cast<std::size_t>(target.index) + 1, no_slot);
        }

        slot_by_entity_[target.index] = static_cast<uint32>(final_transforms.size());
        final_transforms.emplace_back(target, value);
    };

    if (!anim_comp.layers.empty()) {
        const auto& base = anim_comp.layers[0];
        if (base.clip) {
            const clip_binding& bound = bind_(root_ent, base, *target_map);
            const auto& tracks        = base.clip->get_tracks();
            for (std::size_t index = 0; index < tracks.size(); ++index) {
                const auto& track = tracks[index];
                const auto target = bound.targets[index];
                if (!target.is_valid()) {
                    continue;
                }
                auto rest = rest_of(target);
                auto t    = compute_track_transform(
                    base, track, track.get_target_name(), rest, bound.prev_tracks[index]
                );
                if (t) {
                    add_slot(target, *t);
                }
            }

            if (base.blend_transition.duration > 0.0f && base.blend_prev_clip) {
                float32 blend_factor =
                    math::clamp(base.blend_elapsed / base.blend_transition.duration, 0.0f, 1.0f);
                blend_factor = math::apply_easing_bezier(
                    blend_factor,
                    base.blend_transition.interp,
                    base.blend_transition.tangent_in,
                    base.blend_transition.tangent_out
                );

                const auto& prev_tracks = base.blend_prev_clip->get_tracks();
                for (std::size_t index = 0; index < prev_tracks.size(); ++index) {
                    const auto& prev_track = prev_tracks[index];
                    const auto& name       = prev_track.get_target_name();
                    const auto target      = bound.prev_targets[index];
                    if (!target.is_valid() || slot_of(target) != nullptr) {
                        continue;
                    }

                    auto rest = rest_of(target);

                    auto snapshot_it = base.blend_snapshot.find(name);
                    if (snapshot_it != base.blend_snapshot.end()) {
                        add_slot(target, math::lerp(snapshot_it->second, rest, blend_factor));
                    } else {
                        auto prev_result = prev_track.get_transform(base.blend_prev_time);
                        if (prev_result) {
                            transform prev_merged = merge_with_rest(*prev_result, prev_track, rest);
                            add_slot(target, math::lerp(prev_merged, rest, blend_factor));
                        }
                    }
                }
            }
        }
    }

    for (std::size_t i = 1; i < anim_comp.layers.size(); ++i) {
        const auto& layer = anim_comp.layers[i];
        if (!layer.clip || layer.fade_influence <= 0.0f) {
            continue;
        }

        for (const auto& target_name : layer.mask) {
            const auto target = target_of(target_name);
            if (!target.is_valid()) {
                continue;
            }

            auto rest = rest_of(target);
            auto t    = compute_layer_transform(layer, target_name, rest);
            if (!t) {
                continue;
            }

            if (auto* existing = slot_of(target)) {
                *existing = math::lerp(*existing, *t, layer.fade_influence);
            } else {
                add_slot(target, math::lerp(rest, *t, layer.fade_influence));
            }
        }
    }

    const auto* adjustments = reg.try_pool_of<pose_adjustment_component>();
    for (const auto& [name, target] : *target_map) {
        if (adjustments == nullptr || adjustments->size() == 0) {
            break;
        }
        const auto* adjustment = adjustments->get(target);
        if (adjustment == nullptr) {
            continue;
        }
        if (slot_of(target) == nullptr) {
            add_slot(target, rest_of(target));
        }
        auto& adjusted = *slot_of(target);
        adjusted.set_rotation(math::normalize(adjusted.get_rotation() * adjustment->rotation));
        adjusted.set_position(adjusted.get_position() + adjustment->translation);
    }

    auto& transform_sys = world_->system<transform_system>();
    for (const auto& [target_ent, t] : final_transforms) {
        if (reg.try_get<transform_component>(target_ent) == nullptr) {
            continue;
        }

        transform_sys.set_with_matrix(target_ent, t, t.calc_matrix());
    }
}

auto animation_system::blend_to(
    entity root,
    std::size_t index,
    std::shared_ptr<::vw::content::animation_clip> clip,
    std::optional<::vw::content::transition> t
) -> void {
    auto* player = world_->registry().try_get<animation_player_component>(root);
    if (player == nullptr) {
        return;
    }
    auto& layer                     = player->layer(index);
    ::vw::content::transition trans = t.value_or(layer.blend_transition);

    if (trans.duration > 0.0f && layer.clip) {
        if (layer.blend_transition.duration > 0.0f && layer.clip) {
            float32 bf =
                math::clamp(layer.blend_elapsed / layer.blend_transition.duration, 0.0f, 1.0f);
            bf = math::apply_easing_bezier(
                bf,
                layer.blend_transition.interp,
                layer.blend_transition.tangent_in,
                layer.blend_transition.tangent_out
            );

            const auto* target_map = get_cached_target_map(root);

            auto& reg     = world_->registry();
            auto get_rest = [&](const std::string& name) -> transform {
                if (!target_map) {
                    return {};
                }
                auto it = target_map->find(name);
                if (it != target_map->end() && reg.has<animation_target_component>(it->second)) {
                    return reg.get<animation_target_component>(it->second).rest;
                }
                return {};
            };

            auto old_snapshot = std::move(layer.blend_snapshot);
            layer.blend_snapshot.clear();

            for (const auto& track : layer.clip->get_tracks()) {
                const auto& name = track.get_target_name();
                auto cur_result  = track.get_transform(layer.time);
                if (!cur_result) {
                    continue;
                }

                auto rest         = get_rest(name);
                transform blended = merge_with_rest(*cur_result, track, rest);

                auto snapshot_it = old_snapshot.find(name);
                if (snapshot_it != old_snapshot.end()) {
                    blended = math::lerp(snapshot_it->second, blended, bf);
                } else if (layer.blend_prev_clip) {
                    auto* prev_track = layer.blend_prev_clip->get_track(name);
                    if (prev_track) {
                        auto prev_result = prev_track->get_transform(layer.blend_prev_time);
                        if (prev_result) {
                            transform prev_merged =
                                merge_with_rest(*prev_result, *prev_track, rest);
                            blended = math::lerp(prev_merged, blended, bf);
                        }
                    }
                }

                layer.blend_snapshot[name] = blended;
            }
        } else {
            layer.blend_snapshot.clear();
        }

        layer.blend_prev_clip           = layer.clip;
        layer.blend_prev_time           = layer.time;
        layer.blend_prev_playback_speed = layer.playback_speed;
        layer.blend_prev_direction      = layer.direction;
    } else {
        layer.blend_prev_clip = nullptr;
        layer.blend_snapshot.clear();
    }

    layer.clip             = std::move(clip);
    layer.time             = 0.0f;
    layer.blend_elapsed    = 0.0f;
    layer.blend_transition = trans;

    if (layer.clip) {
        layer.mask = layer.clip->get_target_names();
    } else {
        layer.mask.clear();
    }

    if (layer.state != ::vw::content::animation_state::playing) {
        layer.state          = ::vw::content::animation_state::playing;
        layer.direction      = 1.0f;
        layer.fade_is_out    = false;
        layer.fade_influence = 1.0f;
        layer.fade_elapsed   = 0.0f;
    }
    add_active_entity(root);
}

auto animation_system::blend_to_by_name(
    entity root,
    std::size_t index,
    std::string_view name,
    std::optional<::vw::content::transition> t
) -> void {
    auto clip = world_->resource<::vw::content::animation_clip_registry>().get(name);
    if (clip) {
        blend_to(root, index, std::move(clip), t);
    }
}

auto animation_system::apply_pose(
    entity root
) -> void {
    const auto* player = world_->registry().try_get<animation_player_component>(root);
    if (player == nullptr) {
        return;
    }
    if (!get_cached_target_map(root)) {
        build_and_cache_target_map(root);
    }
    apply_animation(root, *player);
}

auto animation_system::adjustment(
    entity target
) -> pose_adjustment_component& {
    if (!world_->has<pose_adjustment_component>(target)) {
        world_->modify(target).with<pose_adjustment_component>();
    }
    return world_->registry().get<pose_adjustment_component>(target);
}

auto animation_system::rebuild_target_map(
    entity root
) -> void {
    build_and_cache_target_map(root);
}

auto animation_system::merge_with_rest(
    const transform& anim, const ::vw::content::animation_track& track, const transform& rest
) -> transform {
    auto has_keyframes = [&](::vw::content::animation_property prop) -> bool {
        const auto* ch = track.get_channel(prop);
        if (!ch) {
            return false;
        }
        return std::visit([](const auto& c) { return c.keyframe_count() > 0; }, *ch);
    };

    transform result = anim;

    if (!has_keyframes(::vw::content::animation_property::position)) {
        result.set_position(rest.get_position());
    }
    if (!has_keyframes(::vw::content::animation_property::rotation)) {
        result.set_rotation(rest.get_rotation());
    }
    if (!has_keyframes(::vw::content::animation_property::scale)) {
        result.set_scale(rest.get_scale());
    }

    return result;
}

}  // namespace vw::ecs
