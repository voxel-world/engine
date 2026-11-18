module vw.core;

import std;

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

constexpr std::array all_properties{
    animation_property::position,
    animation_property::rotation,
    animation_property::scale,
};

template <animation_property Prop>
auto put_in_channel(
    animation_track& track,
    const pose_key& key,
    const typename animation_property_traits<Prop>::type& value
) -> void {
    using value_type = typename animation_property_traits<Prop>::type;

    if (!track.has_channel(Prop)) {
        track.add<Prop>(make_animation_channel<Prop>());
    }

    auto& channel = std::get<animation_channel<value_type>>(*track.get_channel_mut(Prop));

    std::vector<keyframe<value_type>> keys = channel.get_keyframes();
    std::erase_if(keys, [&key](const keyframe<value_type>& present) {
        return std::abs(present.time - key.time) < same_instant_seconds;
    });

    keyframe<value_type> placed{key.time, value};
    placed.interp      = key.interp;
    placed.tangent_in  = key.tangent_in;
    placed.tangent_out = key.tangent_out;
    keys.push_back(placed);

    channel.set_keyframes(std::move(keys));
}

auto drop_in_channel(
    animation_track& track, animation_property property, float32 from, float32 to
) -> uint32 {
    auto* channel_var = track.get_channel_mut(property);
    if (channel_var == nullptr) {
        return 0;
    }

    const uint32 dropped = std::visit(
        [from, to](auto& channel) -> uint32 {
            auto keys         = channel.get_keyframes();
            const auto before = keys.size();

            std::erase_if(keys, [from, to](const auto& present) {
                return                                             //
                    present.time > from - same_instant_seconds &&  //
                    present.time < to + same_instant_seconds;
            });

            const auto removed = static_cast<uint32>(before - keys.size());
            if (removed > 0) {
                channel.set_keyframes(std::move(keys));
            }
            return removed;
        },
        *channel_var
    );

    const bool emptied = std::visit(
        [](const auto& channel) { return channel.is_empty(); }, *track.get_channel(property)
    );
    if (emptied) {
        track.remove_channel(property);
    }
    return dropped;
}

}  // namespace

auto animation_track::put_key(
    const pose_key& key
) -> void {
    if (key.position) {
        put_in_channel<animation_property::position>(*this, key, *key.position);
    }
    if (key.rotation) {
        put_in_channel<animation_property::rotation>(*this, key, *key.rotation);
    }
    if (key.scale) {
        put_in_channel<animation_property::scale>(*this, key, *key.scale);
    }
    mark_dirty();
}

auto animation_track::drop_keys(
    std::optional<animation_property> property, float32 from, float32 to
) -> uint32 {
    uint32 dropped = 0;
    for (const animation_property candidate : all_properties) {
        if (!property || *property == candidate) {
            dropped += drop_in_channel(*this, candidate, from, to);
        }
    }

    if (dropped > 0) {
        mark_dirty();
    }
    return dropped;
}

auto animation_track::keyframe_count() const -> std::size_t {
    std::size_t count = 0;
    for (const animation_channel_variant& channel_var : channels_) {
        count +=
            std::visit([](const auto& channel) { return channel.keyframe_count(); }, channel_var);
    }
    return count;
}

}  // namespace vw::content
