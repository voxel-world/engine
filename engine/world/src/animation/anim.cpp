module vw.world.content;

import std;
import vw.core;

namespace vw::content {

animation_track::animation_track(
    std::string target_name, float32 fps
)
    : target_name_(std::move(target_name)), compiled_fps_(fps) {}

auto animation_track::retargeted(
    std::string target_name
) const -> animation_track {
    animation_track moved = *this;
    moved.target_name_    = std::move(target_name);
    return moved;
}

auto animation_track::recompile_if_needed() const -> void {
    if (!is_dirty_) {
        return;
    }

    cached_duration_ = 0.0F;
    for (const auto& channel_var : channels_) {
        std::visit(
            [&](const auto& channel) {
                const auto duration_result = channel.get_duration();
                if (duration_result && *duration_result > cached_duration_) {
                    cached_duration_ = *duration_result;
                }
            },
            channel_var
        );
    }

    if (cached_duration_ <= 0.0F && channels_.empty()) {
        is_dirty_ = false;
        return;
    }

    frame_time_ = 1.0F / compiled_fps_;

    const uint32 frame_count = cached_duration_ > 0.0F ?
        static_cast<uint32>(std::ceil(cached_duration_ / frame_time_)) + 1 :
        1;

    compiled_transforms_.clear();
    compiled_transforms_.reserve(frame_count);

    for (uint32 i = 0; i < frame_count; ++i) {
        const float32 time = static_cast<float32>(i) * frame_time_;

        transform t;

        for (const auto& channel_var : channels_) {
            std::visit(
                [&](const auto& channel) {
                    const auto value_result = channel.evaluate(time);
                    if (!value_result) {
                        return;
                    }

                    const auto property = channel.get_property();
                    auto value          = value_result.value();

                    if constexpr (std::is_same_v<decltype(value), vec3f>) {
                        switch (property) {
                            case animation_property::position:
                                t.set_position(value);
                                break;
                            case animation_property::scale:
                                t.set_scale(value);
                                break;
                            default:
                                break;
                        }
                    } else if constexpr (std::is_same_v<decltype(value), quat>) {
                        t.set_rotation(value);
                    }
                },
                channel_var
            );
        }

        compiled_transforms_.push_back(t);
    }

    is_dirty_ = false;
}

auto animation_track::get_transform(
    float32 time
) const -> std::expected<transform, error_type> {
    recompile_if_needed();

    if (compiled_transforms_.empty()) {
        return std::unexpected(error_type::empty);
    }

    if (compiled_transforms_.size() == 1) {
        return compiled_transforms_[0];
    }

    const float32 frame_f  = time / frame_time_;
    const auto frame_index = static_cast<uint32>(frame_f);

    if (frame_index >= compiled_transforms_.size() - 1) {
        return compiled_transforms_.back();
    }

    const float32 frac = frame_f - static_cast<float32>(frame_index);

    return math::lerp(
        compiled_transforms_[frame_index], compiled_transforms_[frame_index + 1], frac
    );
}

auto animation_track::get_duration() const -> float32 {
    recompile_if_needed();
    return cached_duration_;
}

auto animation_track::get_frame_time() const -> float32 {
    recompile_if_needed();
    return frame_time_;
}

auto animation_track::add_impl(
    animation_channel_variant channel
) -> void {
    animation_property prop{};
    std::visit([&](const auto& ch) { prop = ch.get_property(); }, channel);

    for (auto& existing_channel : channels_) {
        bool should_replace = false;
        std::visit(
            [&](const auto& ch) { should_replace = ch.get_property() == prop; }, existing_channel
        );

        if (should_replace) {
            existing_channel = std::move(channel);
            is_dirty_        = true;
            return;
        }
    }

    channels_.push_back(std::move(channel));
    is_dirty_ = true;
}

auto animation_track::remove_channel(
    animation_property prop
) -> void {
    const auto removed = std::ranges::remove_if(channels_, [prop](const auto& channel_var) {
        bool matches = false;
        std::visit([&](const auto& ch) { matches = ch.get_property() == prop; }, channel_var);
        return matches;
    });

    if (!removed.empty()) {
        channels_.erase(removed.begin(), removed.end());
        is_dirty_ = true;
    }
}

auto animation_track::get_channel(
    animation_property prop
) const -> const animation_channel_variant* {
    for (const auto& channel_var : channels_) {
        bool found = false;
        std::visit(
            [&](const auto& channel) { found = channel.get_property() == prop; }, channel_var
        );

        if (found) {
            return &channel_var;
        }
    }
    return nullptr;
}

auto animation_track::get_channel_mut(
    animation_property prop
) -> animation_channel_variant* {
    for (auto& channel_var : channels_) {
        bool found = false;
        std::visit(
            [&](const auto& channel) { found = channel.get_property() == prop; }, channel_var
        );

        if (found) {
            return &channel_var;
        }
    }
    return nullptr;
}

auto animation_track::has_channel(
    animation_property prop
) const -> bool {
    return get_channel(prop) != nullptr;
}

namespace {

auto next_clip_revision() -> uint64 {
    static std::atomic<uint64> counter{0};
    return counter.fetch_add(1, std::memory_order_relaxed) + 1;
}

}  // namespace

animation_clip::animation_clip(
    std::string name
)
    : name_(std::move(name)), revision_(next_clip_revision()) {}

auto animation_clip::add_track(
    animation_track track
) -> void {
    const std::string_view target_name = track.get_target_name();

    for (auto& existing_track : tracks_) {
        if (existing_track.get_target_name() == target_name) {
            existing_track = std::move(track);
            return;
        }
    }

    tracks_.push_back(std::move(track));
    revision_ = next_clip_revision();
}

auto animation_clip::get_track(
    std::string_view target_name
) const -> const animation_track* {
    for (const auto& track : tracks_) {
        if (track.get_target_name() == target_name) {
            return &track;
        }
    }
    return nullptr;
}

auto animation_clip::get_track_mut(
    std::string_view target_name
) -> animation_track* {
    for (auto& track : tracks_) {
        if (track.get_target_name() == target_name) {
            return &track;
        }
    }
    return nullptr;
}

auto animation_clip::has_track(
    std::string_view target_name
) const -> bool {
    return get_track(target_name) != nullptr;
}

auto animation_clip::remove_track(
    std::string_view target_name
) -> void {
    const auto removed = std::ranges::remove_if(tracks_, [target_name](const auto& track) {
        return track.get_target_name() == target_name;
    });
    tracks_.erase(removed.begin(), removed.end());
    revision_ = next_clip_revision();
}

auto animation_clip::get_duration() const -> float32 {
    float32 max_duration = 0.0F;

    for (const auto& track : tracks_) {
        max_duration = std::max(max_duration, track.get_duration());
    }

    return max_duration;
}

auto animation_clip::set_name(
    std::string name
) -> void {
    name_ = std::move(name);
}

auto animation_clip::set_rig(
    std::string rig
) -> void {
    rig_ = std::move(rig);
}

auto animation_clip::get_target_names() const -> std::unordered_set<std::string> {
    std::unordered_set<std::string> names;
    for (const auto& track : tracks_) {
        names.insert(track.get_target_name());
    }
    return names;
}

auto animation_clip::add_event(
    animation_event event
) -> void {
    const auto slot = std::ranges::upper_bound(events_, event.time, {}, &animation_event::time);
    events_.insert(slot, std::move(event));
}

auto animation_clip::set_events(
    std::vector<animation_event> events
) -> void {
    std::ranges::stable_sort(events, {}, &animation_event::time);
    events_ = std::move(events);
}

namespace {

auto has_whitespace(
    std::string_view text
) -> bool {
    return std::ranges::any_of(text, [](char c) {
        return std::isspace(static_cast<unsigned char>(c)) != 0;
    });
}

}  // namespace

auto find_problems(
    const animation_clip& clip
) -> std::vector<std::string> {
    std::vector<std::string> problems;
    const float32 duration = clip.get_duration();

    for (const auto& event : clip.get_events()) {
        if (event.name.empty()) {
            problems.push_back(std::format("an event at {:.3g} s has no name", event.time));
        } else if (has_whitespace(event.name)) {
            problems.push_back(std::format("event '{}' has whitespace in its name", event.name));
        }
        if (has_whitespace(event.payload)) {
            problems.push_back(std::format("event '{}' has whitespace in its payload", event.name));
        }
        if (event.time < 0.0F) {
            problems.push_back(std::format("event '{}' is before the clip starts", event.name));
        } else if (event.time > duration) {
            problems.push_back(
                std::format(
                    "event '{}' at {:.3g} s is past the end of the clip at {:.3g} s",
                    event.name,
                    event.time,
                    duration
                )
            );
        }
    }

    return problems;
}

namespace {

constexpr int32 max_laps_per_step = 256;

auto cross_forward(
    const std::vector<animation_event>& events,
    float32 from,
    float32 to,
    bool include_to,
    std::vector<const animation_event*>& crossed
) -> void {
    for (const auto& event : events) {
        if (event.time >= from && (event.time < to || (include_to && event.time == to))) {
            crossed.push_back(&event);
        }
    }
}

auto cross_backward(
    const std::vector<animation_event>& events,
    float32 from,
    float32 to,
    bool include_to,
    std::vector<const animation_event*>& crossed
) -> void {
    for (const auto& event : events | std::views::reverse) {
        if (event.time <= from && (event.time > to || (include_to && event.time == to))) {
            crossed.push_back(&event);
        }
    }
}

auto advance_once(
    animation_layer& layer,
    float32 step,
    float32 duration,
    std::vector<const animation_event*>& crossed
) -> void {
    const auto& events   = layer.clip->get_events();
    const float32 target = layer.time + step;

    if (step >= 0.0F) {
        if (target >= duration) {
            cross_forward(events, layer.time, duration, true, crossed);
            layer.time  = duration;
            layer.state = animation_state::stopped;
            return;
        }
        cross_forward(events, layer.time, target, false, crossed);
        layer.time = target;
        return;
    }

    if (target <= 0.0F) {
        cross_backward(events, layer.time, 0.0F, true, crossed);
        layer.time  = 0.0F;
        layer.state = animation_state::stopped;
        return;
    }
    cross_backward(events, layer.time, target, false, crossed);
    layer.time = target;
}

auto advance_loop(
    animation_layer& layer,
    float32 step,
    float32 duration,
    std::vector<const animation_event*>& crossed
) -> void {
    const auto& events = layer.clip->get_events();
    float32 remaining  = std::abs(step);

    for (int32 lap = 0; lap < max_laps_per_step && remaining > 0.0F; ++lap) {
        if (step > 0.0F) {
            const float32 target = layer.time + remaining;
            if (target < duration) {
                cross_forward(events, layer.time, target, false, crossed);
                layer.time = target;
                return;
            }
            cross_forward(events, layer.time, duration, true, crossed);
            remaining -= duration - layer.time;
            layer.time = 0.0F;
        } else {
            const float32 target = layer.time - remaining;
            if (target > 0.0F) {
                cross_backward(events, layer.time, target, false, crossed);
                layer.time = target;
                return;
            }
            cross_backward(events, layer.time, 0.0F, true, crossed);
            remaining -= layer.time;
            layer.time = duration;
        }
    }
}

auto advance_ping_pong(
    animation_layer& layer,
    float32 step,
    float32 duration,
    std::vector<const animation_event*>& crossed
) -> void {
    const auto& events = layer.clip->get_events();
    float32 remaining  = std::abs(step);
    bool forward       = step > 0.0F;

    for (int32 lap = 0; lap < max_laps_per_step && remaining > 0.0F; ++lap) {
        if (forward) {
            const float32 target = layer.time + remaining;
            if (target < duration) {
                cross_forward(events, layer.time, target, false, crossed);
                layer.time = target;
                return;
            }
            cross_forward(events, layer.time, duration, false, crossed);
            remaining -= duration - layer.time;
            layer.time = duration;
        } else {
            const float32 target = layer.time - remaining;
            if (target > 0.0F) {
                cross_backward(events, layer.time, target, false, crossed);
                layer.time = target;
                return;
            }
            cross_backward(events, layer.time, 0.0F, false, crossed);
            remaining -= layer.time;
            layer.time = 0.0F;
        }
        forward         = !forward;
        layer.direction = -layer.direction;
    }
}

}  // namespace

auto animation_layer::play() -> void {
    if (state != animation_state::playing) {
        state          = animation_state::playing;
        time           = 0.0f;
        direction      = 1.0f;
        fade_influence = 1.0f;
        fade_is_out    = false;
        fade_elapsed   = 0.0f;
    }
}

auto animation_layer::play(
    const transition& fade, float32 from_influence
) -> void {
    const bool fading_out = state == animation_state::playing && fade_is_out;

    fade_in        = fade;
    fade_influence = fading_out ? fade_influence : from_influence;
    fade_elapsed   = fade.duration * fade_influence;
    fade_is_out    = false;

    if (state != animation_state::playing) {
        state     = animation_state::playing;
        time      = 0.0f;
        direction = 1.0f;
    }
}

auto animation_layer::pause() -> void {
    if (state == animation_state::playing) {
        state = animation_state::paused;
    }
}

auto animation_layer::stop() -> void {
    state          = animation_state::stopped;
    time           = 0.0f;
    fade_influence = 0.0f;
    fade_is_out    = false;
}

auto animation_layer::stop(
    const transition& fade
) -> void {
    fade_out     = fade;
    fade_is_out  = true;
    fade_elapsed = 0.0f;
}

auto animation_layer::resume() -> void {
    if (state == animation_state::paused) {
        state = animation_state::playing;
    }
}

auto animation_layer::clear() -> void {
    *this = animation_layer{};
}

auto advance_layer_time(
    animation_layer& layer, float32 delta_time, std::vector<const animation_event*>& crossed
) -> void {
    if (!layer.clip || layer.state != animation_state::playing) {
        return;
    }

    const float32 step     = delta_time * layer.playback_speed * layer.direction;
    const float32 duration = layer.clip->get_duration();

    switch (layer.loop_mode) {
        case animation_loop_mode::once:
            advance_once(layer, step, duration, crossed);
            return;
        case animation_loop_mode::loop:
            if (duration > 0.0F) {
                advance_loop(layer, step, duration, crossed);
            }
            return;
        case animation_loop_mode::ping_pong:
            if (duration > 0.0F) {
                advance_ping_pong(layer, step, duration, crossed);
            }
            return;
    }
}

auto animation_clip_registry::create(
    std::string_view name
) -> std::shared_ptr<animation_clip> {
    std::string name_str(name);
    auto clip                   = std::make_shared<animation_clip>(name_str);
    clips_[std::move(name_str)] = clip;
    return clip;
}

auto animation_clip_registry::add(
    std::string_view name, std::shared_ptr<animation_clip> clip
) -> void {
    clips_[std::string(name)] = std::move(clip);
}

auto animation_clip_registry::get(
    std::string_view name
) const -> std::shared_ptr<animation_clip> {
    const auto it = clips_.find(name);
    return it != clips_.end() ? it->second : nullptr;
}

auto animation_clip_registry::has(
    std::string_view name
) const -> bool {
    return clips_.contains(name);
}

auto animation_clip_registry::remove(
    std::string_view name
) -> void {
    const auto it = clips_.find(name);
    if (it != clips_.end()) {
        clips_.erase(it);
    }
}

auto animation_clip_registry::clear() -> void {
    clips_.clear();
}

auto animation_fsm::add_state(
    state_node state
) -> void {
    auto name = state.name;
    states_.emplace(std::move(name), std::move(state));
}

auto animation_fsm::set_entry_state(
    std::string_view name
) -> void {
    entry_state_   = std::string(name);
    current_state_ = entry_state_;
}

auto animation_fsm::get_current_state_node() const -> const state_node* {
    const auto it = states_.find(current_state_);
    return it != states_.end() ? &it->second : nullptr;
}

auto fsm_blackboard::set(
    std::string_view name, float32 value
) -> void {
    const auto it = std::ranges::find(values_, name, &std::pair<std::string, float32>::first);
    if (it != values_.end()) {
        it->second = value;
        return;
    }

    values_.emplace_back(std::string{name}, value);
}

auto fsm_blackboard::get(
    std::string_view name
) const -> float32 {
    const auto it = std::ranges::find(values_, name, &std::pair<std::string, float32>::first);
    return it != values_.end() ? it->second : 0.0F;
}

auto fsm_condition::holds(
    const fsm_blackboard& board
) const -> bool {
    const auto actual = board.get(parameter);

    switch (compare) {
        case fsm_compare::equal:
            return actual == value;
        case fsm_compare::not_equal:
            return actual != value;
        case fsm_compare::less:
            return actual < value;
        case fsm_compare::less_equal:
            return actual <= value;
        case fsm_compare::greater:
            return actual > value;
        case fsm_compare::greater_equal:
            return actual >= value;
    }

    return false;
}

auto animation_fsm::add_any_transition(
    transition_rule rule
) -> void {
    any_transitions_.push_back(std::move(rule));
}

auto animation_fsm::match_(
    const transition_rule& rule,
    const animation_layer& layer,
    trigger_set& triggers,
    const fsm_blackboard& board
) const -> bool {
    if (rule.wait_until_end && layer.state != animation_state::stopped) {
        return false;
    }
    if (rule.wait_until_blend && layer.is_blending()) {
        return false;
    }

    if (!rule.trigger_name.empty() && !triggers.contains(rule.trigger_name)) {
        return false;
    }

    return std::ranges::all_of(rule.conditions, [&board](const fsm_condition& condition) {
        return condition.holds(board);
    });
}

auto animation_fsm::result_of_(
    const transition_rule& rule
) const -> std::optional<transition_result> {
    const auto target_it = states_.find(rule.target_state);
    if (target_it == states_.end()) {
        return std::nullopt;
    }

    const auto& target = target_it->second;
    return transition_result{
        .target_state    = rule.target_state,
        .clip            = target.clip,
        .loop_mode       = target.loop_mode,
        .playback_speed  = target.playback_speed,
        .blend           = rule.blend,
        .layer_blend_in  = target.layer_blend_in,
        .layer_blend_out = target.layer_blend_out,
    };
}

auto animation_fsm::evaluate(
    const animation_layer& layer, trigger_set& triggers, const fsm_blackboard& board
) -> std::optional<transition_result> {
    for (const auto& rule : any_transitions_) {
        if (rule.target_state == current_state_ || !match_(rule, layer, triggers, board)) {
            continue;
        }

        auto result = result_of_(rule);
        if (result.has_value()) {
            triggers.erase(rule.trigger_name);
            return result;
        }
    }

    const auto it = states_.find(current_state_);
    if (it == states_.end()) {
        return std::nullopt;
    }

    for (const auto& rule : it->second.transitions) {
        if (!match_(rule, layer, triggers, board)) {
            continue;
        }

        auto result = result_of_(rule);
        if (result.has_value()) {
            triggers.erase(rule.trigger_name);
            return result;
        }
    }

    return std::nullopt;
}

auto animation_fsm::apply_transition(
    const transition_result& result
) -> void {
    current_state_ = result.target_state;
}

}  // namespace vw::content
