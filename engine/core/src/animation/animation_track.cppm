export module vw.core:animation.track;

import std;

import :types;
import :math;
import :animation.keyframe;
import :animation.channel;

export namespace vw::content {

inline constexpr float32 same_instant_seconds = 1e-3F;

struct pose_key {
    float32 time = 0.0F;

    std::optional<vec3f> position;
    std::optional<quat> rotation;
    std::optional<vec3f> scale;

    math::interpolation_type interp = math::interpolation_type::linear;
    float32 tangent_in              = 0.0F;
    float32 tangent_out             = 1.0F;
};

class animation_track final {
public:
    enum class error_type : uint8 { empty };

    explicit animation_track(std::string target_name, float32 fps = 60.0F);

    template <animation_property Prop>
    auto add(
        animation_channel_for<Prop> channel
    ) -> void {
        add_impl(animation_channel_variant(std::move(channel)));
    }

    auto remove_channel(animation_property prop) -> void;
    auto put_key(const pose_key& key) -> void;
    auto drop_keys(std::optional<animation_property> property, float32 from, float32 to) -> uint32;
    [[nodiscard]] auto keyframe_count() const -> std::size_t;

    [[nodiscard]] auto get_transform(float32 time) const -> std::expected<transform, error_type>;
    [[nodiscard]] auto get_duration() const -> float32;
    [[nodiscard]] auto get_frame_time() const -> float32;

    [[nodiscard]] auto get_target_name() const -> const std::string& {
        return target_name_;
    }

    [[nodiscard]] auto retargeted(std::string target_name) const -> animation_track;

    [[nodiscard]] auto get_channel(animation_property prop) const
        -> const animation_channel_variant*;
    [[nodiscard]] auto get_channel_mut(animation_property prop) -> animation_channel_variant*;
    [[nodiscard]] auto has_channel(animation_property prop) const -> bool;

    [[nodiscard]] auto get_channels() const -> const std::vector<animation_channel_variant>& {
        return channels_;
    }

    [[nodiscard]] auto get_fps() const -> float32 {
        return compiled_fps_;
    }

    auto mark_dirty() -> void {
        is_dirty_ = true;
    }

private:
    auto add_impl(animation_channel_variant channel) -> void;
    auto recompile_if_needed() const -> void;

    std::string target_name_;
    std::vector<animation_channel_variant> channels_;

    mutable bool is_dirty_ = true;
    mutable float32 compiled_fps_;
    mutable float32 frame_time_      = 0.0F;
    mutable float32 cached_duration_ = 0.0F;
    mutable std::vector<transform> compiled_transforms_;
};

}  // namespace vw::content
