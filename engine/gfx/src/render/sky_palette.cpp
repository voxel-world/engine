module vw.gfx;

import std;
import vw.core;

namespace vw::gfx {

namespace {

auto sky_number(
    const json::cursor& at, float32 low, float32 high
) -> std::expected<float32, std::string> {
    const auto value = at.number();
    if (!value) {
        return std::unexpected{json::describe(value.error())};
    }
    if (!std::isfinite(*value) || *value < low || *value > high) {
        return std::unexpected{std::format("{} must be in [{}, {}]", at.path(), low, high)};
    }
    return static_cast<float32>(*value);
}

auto sky_color(
    const json::cursor& at
) -> std::expected<vec3f, std::string> {
    const auto channels = at.elements();
    if (!channels) {
        return std::unexpected{json::describe(channels.error())};
    }
    if (channels->size() != 3) {
        return std::unexpected{std::format("{} needs three RGB channels", at.path())};
    }
    std::array<float32, 3> color{};
    for (std::size_t i = 0; i < color.size(); ++i) {
        const auto channel = sky_number((*channels)[i], 0.0F, 1.0F);
        if (!channel) {
            return std::unexpected{channel.error()};
        }
        color[i] = *channel;
    }
    return vec3f{color[0], color[1], color[2]};
}

}  // namespace

auto parse_sky_palette(
    std::string_view text
) -> std::expected<sky_palette, std::string> {
    const auto root = json::parse(text);
    if (!root) {
        return std::unexpected{json::describe(root.error())};
    }
    const auto keys = json::cursor{*root}["keys"].elements();
    if (!keys) {
        return std::unexpected{json::describe(keys.error())};
    }
    if (keys->size() < 2) {
        return std::unexpected{std::string{"$.keys needs at least two sky keys"}};
    }

    sky_palette palette;
    palette.keys.reserve(keys->size());
    for (const auto& entry : *keys) {
        const auto elevation = sky_number(entry["elevation"], -90.0F, 90.0F);
        if (!elevation) {
            return std::unexpected{elevation.error()};
        }
        if (!palette.keys.empty() && *elevation <= palette.keys.back().elevation) {
            return std::unexpected{
                std::format("{}.elevation must exceed the preceding elevation", entry.path())
            };
        }
        const auto stars = sky_number(entry["stars"], 0.0F, 1.0F);
        if (!stars) {
            return std::unexpected{stars.error()};
        }
        sky_key key{};
        key.elevation = *elevation;
        key.stars     = *stars;
        for (const auto& [name, target] : {
                 std::pair{"horizon", &key.horizon},
                 std::pair{"zenith", &key.zenith},
                 std::pair{"glow", &key.glow},
                 std::pair{"band", &key.band},
             }) {
            const auto color = sky_color(entry[name]);
            if (!color) {
                return std::unexpected{color.error()};
            }
            *target = *color;
        }
        palette.keys.push_back(key);
    }
    return palette;
}

auto load_sky_palette(
    const std::filesystem::path& path
) -> std::expected<sky_palette, std::string> {
    const auto text = fs::read_text(path);
    if (!text) {
        return std::unexpected{text.error().describe()};
    }
    return parse_sky_palette(*text);
}

auto sample_sky(
    const sky_palette& palette, float32 elevation
) -> sky_key {
    if (palette.keys.empty()) {
        return {};
    }
    const auto upper = std::ranges::lower_bound(palette.keys, elevation, {}, &sky_key::elevation);
    if (upper == palette.keys.end()) {
        return palette.keys.back();
    }
    if (upper == palette.keys.begin() || upper->elevation == elevation) {
        return *upper;
    }
    const auto& lower    = *std::prev(upper);
    const float32 weight = (elevation - lower.elevation) / (upper->elevation - lower.elevation);
    return {
        .elevation = elevation,
        .horizon   = math::lerp(lower.horizon, upper->horizon, weight),
        .zenith    = math::lerp(lower.zenith, upper->zenith, weight),
        .glow      = math::lerp(lower.glow, upper->glow, weight),
        .band      = math::lerp(lower.band, upper->band, weight),
        .stars     = std::lerp(lower.stars, upper->stars, weight),
    };
}

}  // namespace vw::gfx
