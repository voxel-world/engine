export module vw.gfx:render.day_night;

import std;

import vw.core;
import :renderer;

export namespace vw::gfx {

struct sky_key {
    float32 elevation;
    vec3f horizon;
    vec3f zenith;
    vec3f glow;
    vec3f band;
    float32 stars;
};

struct sky_palette {
    std::vector<sky_key> keys;
};

[[nodiscard]] auto parse_sky_palette(std::string_view text)
    -> std::expected<sky_palette, std::string>;
[[nodiscard]] auto load_sky_palette(const std::filesystem::path& path)
    -> std::expected<sky_palette, std::string>;
[[nodiscard]] auto sample_sky(const sky_palette& palette, float32 elevation) -> sky_key;

class day_night_cycle {
public:
    [[nodiscard]] auto load_palette(const std::filesystem::path& path)
        -> std::expected<void, std::string>;
    [[nodiscard]] auto sky() const -> sky_settings;
    auto pin_sun(float32 elevation_degrees, float32 azimuth_degrees) -> void;
    auto tick(float32 delta_time, renderer& target) -> void;
    auto apply(renderer& target) const -> void;
    [[nodiscard]] auto key_light() const -> directional_light_settings;
    auto step(float32 delta, renderer& target) -> void;
    auto draw_controls(renderer& target) -> void;

    [[nodiscard]] auto get_time_of_day() const -> float32 {
        return time_of_day_;
    }
    auto set_time_of_day(float32 time_of_day) -> void;

    [[nodiscard]] auto get_day_length_seconds() const -> float32 {
        return day_length_seconds_;
    }
    auto set_day_length_seconds(
        float32 seconds
    ) -> void {
        day_length_seconds_ = seconds;
    }

    [[nodiscard]] auto is_running() const -> bool {
        return running_;
    }
    auto set_running(
        bool running
    ) -> void {
        running_ = running;
    }

    [[nodiscard]] auto get_night_intensity() const -> float32 {
        return night_intensity_;
    }
    auto set_night_intensity(
        float32 intensity
    ) -> void {
        night_intensity_ = intensity;
    }

    [[nodiscard]] auto get_moon_intensity() const -> float32 {
        return moon_intensity_;
    }
    auto set_moon_intensity(
        float32 intensity
    ) -> void {
        moon_intensity_ = intensity;
    }

    [[nodiscard]] auto hour() const -> int32;
    [[nodiscard]] auto minute() const -> int32;

private:
    [[nodiscard]] auto sun_of_(float32 angle) const -> vec3f;
    [[nodiscard]] auto moon_of_(float32 angle) const -> vec3f;
    [[nodiscard]] auto sun_angle_() const -> float32;
    [[nodiscard]] auto key_light_(vec3f sun, vec3f moon) const -> directional_light_settings;

    sky_palette palette_;
    std::filesystem::path palette_path_;
    std::string palette_error_;
    std::optional<vec3f> pinned_sun_;

    float32 time_of_day_        = 0.5f;
    float32 day_length_seconds_ = 120.0f;
    float32 night_intensity_    = 0.06f;
    float32 moon_intensity_     = 0.08f;
    float32 moon_tilt_          = 0.3f;
    float32 sun_tilt_           = 0.42f;
    bool running_               = true;
};

}  // namespace vw::gfx
