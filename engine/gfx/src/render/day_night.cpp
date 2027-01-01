module;

#include <imgui.h>

module vw.gfx;

import std;
import vw.core;

namespace vw::gfx {

namespace {

auto mixed(
    const vec3f& from, const vec3f& to, float32 t
) -> vec3f {
    return vec3f{
        std::lerp(from.x, to.x, t),
        std::lerp(from.y, to.y, t),
        std::lerp(from.z, to.z, t),
    };
}

}  // namespace

auto day_night_cycle::load_palette(
    const std::filesystem::path& path
) -> std::expected<void, std::string> {
    auto palette = load_sky_palette(path);
    if (!palette) {
        return std::unexpected(palette.error());
    }
    palette_      = std::move(*palette);
    palette_path_ = path;
    palette_error_.clear();
    return {};
}

auto day_night_cycle::pin_sun(
    float32 elevation_degrees, float32 azimuth_degrees
) -> void {
    const float32 elevation = math::radians(elevation_degrees);
    const float32 azimuth   = math::radians(azimuth_degrees);
    pinned_sun_             = vec3f{
        std::cos(elevation) * std::cos(azimuth),
        std::sin(elevation),
        std::cos(elevation) * std::sin(azimuth),
    };
    running_ = false;
}

auto day_night_cycle::sun_of_(
    float32 angle
) const -> vec3f {
    if (pinned_sun_) {
        return *pinned_sun_;
    }
    return math::normalize(vec3f{std::cos(angle), std::sin(angle), sun_tilt_});
}

auto day_night_cycle::moon_of_(
    float32 angle
) const -> vec3f {
    if (pinned_sun_) {
        return -*pinned_sun_;
    }
    return math::normalize(vec3f{-std::cos(angle), -std::sin(angle), moon_tilt_});
}

auto day_night_cycle::sky() const -> sky_settings {
    const float32 angle     = sun_angle_();
    const vec3f sun         = sun_of_(angle);
    const float32 elevation = math::degrees(std::asin(std::clamp(sun.y, -1.0F, 1.0F)));
    const sky_key colors    = sample_sky(palette_, elevation);
    return {
        .enabled = !palette_.keys.empty(),
        .sun     = sun,
        .moon    = moon_of_(angle),
        .horizon = colors.horizon,
        .zenith  = colors.zenith,
        .glow    = colors.glow,
        .band    = colors.band,
        .stars   = colors.stars,
    };
}

auto day_night_cycle::tick(
    float32 delta_time, renderer& target
) -> void {
    if (running_) {
        set_time_of_day(time_of_day_ + (delta_time / std::max(1.0f, day_length_seconds_)));
    }
    apply(target);
}

auto day_night_cycle::step(
    float32 delta, renderer& target
) -> void {
    set_time_of_day(time_of_day_ + delta);
    apply(target);
}

auto day_night_cycle::draw_controls(
    renderer& target
) -> void {
    ImGui::Text("%02d:%02d %s", hour(), minute(), running_ ? "" : "(paused)");

    float32 time = time_of_day_;
    if (ImGui::SliderFloat("Time", &time, 0.0f, 1.0f, "%.3f")) {
        set_time_of_day(time);
        apply(target);
    }
    ImGui::SliderFloat("Day (s)", &day_length_seconds_, 8.0f, 600.0f, "%.0f");
    ImGui::Checkbox("Sun moves", &running_);
    ImGui::SliderFloat("Moon", &moon_intensity_, 0.0f, 0.5f, "%.2f");
    if (!palette_path_.empty() && ImGui::Button("Reload sky palette")) {
        if (auto loaded = load_palette(palette_path_)) {
            apply(target);
        } else {
            palette_error_ = loaded.error();
        }
    }
    if (!palette_error_.empty()) {
        ImGui::TextWrapped("%s", palette_error_.c_str());
    }
}

auto day_night_cycle::set_time_of_day(
    float32 time_of_day
) -> void {
    time_of_day_ = time_of_day - std::floor(time_of_day);
    pinned_sun_.reset();
}

auto day_night_cycle::hour() const -> int32 {
    return static_cast<int32>(time_of_day_ * 24.0f);
}

auto day_night_cycle::minute() const -> int32 {
    return static_cast<int32>(((time_of_day_ * 24.0f) - static_cast<float32>(hour())) * 60.0f);
}

auto day_night_cycle::sun_angle_() const -> float32 {
    return (time_of_day_ - 0.25f) * 2.0f * math::pi;
}

auto day_night_cycle::key_light() const -> directional_light_settings {
    const float32 angle = sun_angle_();
    return key_light_(sun_of_(angle), moon_of_(angle));
}

auto day_night_cycle::key_light_(
    vec3f sun, vec3f moon
) const -> directional_light_settings {
    const float32 height = std::clamp(sun.y, -1.0f, 1.0f);
    const float32 day    = std::clamp((height + 0.12f) / 0.35f, 0.0f, 1.0f);
    const float32 low    = 1.0f - std::clamp(std::abs(height) / 0.30f, 0.0f, 1.0f);

    const vec3f noon{1.0f, 0.97f, 0.92f};
    const vec3f dusk{1.0f, 0.62f, 0.34f};
    const vec3f night{0.42f, 0.52f, 0.78f};

    directional_light_settings light;
    if (sun.y >= 0.0f) {
        light.direction = -sun;
        light.intensity = std::lerp(night_intensity_, 1.0f, day);
        light.color     = mixed(night, mixed(noon, dusk, low), day);
        light.source    = key_light::sun;
    } else {
        light.direction = -moon;
        light.intensity = moon_intensity_;
        light.color     = night;
        light.source    = key_light::moon;
    }
    return light;
}

auto day_night_cycle::apply(
    renderer& target
) const -> void {
    const sky_settings frame  = sky();
    target.get_sky_settings() = frame;
    const float32 height      = std::clamp(frame.sun.y, -1.0f, 1.0f);
    const float32 day         = std::clamp((height + 0.12f) / 0.35f, 0.0f, 1.0f);
    const float32 low         = 1.0f - std::clamp(std::abs(height) / 0.30f, 0.0f, 1.0f);

    const directional_light_settings shaped = key_light_(frame.sun, frame.moon);
    auto& light                             = target.get_directional_light_settings();
    light.direction                         = shaped.direction;
    light.intensity                         = shaped.intensity;
    light.color                             = shaped.color;
    light.source                            = shaped.source;

    const vec3f sky_day{0.40f, 0.60f, 0.90f};
    const vec3f sky_dusk{0.55f, 0.36f, 0.30f};
    const vec3f sky_night{0.03f, 0.04f, 0.09f};

    const vec3f sky = mixed(sky_night, mixed(sky_day, sky_dusk, low), day);

    if (!frame.enabled) {
        target.set_clear_color(sky.x, sky.y, sky.z, 1.0F);
    }
    target.get_fog_settings().color = frame.enabled ? frame.horizon : sky;

    auto& ambient = target.get_ambient_settings();
    ambient.sky   = vec3f{
        (sky.x * 0.6f) + 0.020f,
        (sky.y * 0.6f) + 0.025f,
        (sky.z * 0.6f) + 0.040f,
    };

    ambient.ground = mixed(vec3f{0.030f, 0.035f, 0.055f}, vec3f{0.20f, 0.17f, 0.14f}, day);
}

}  // namespace vw::gfx
