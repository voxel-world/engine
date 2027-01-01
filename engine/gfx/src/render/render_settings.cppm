export module vw.gfx:renderer.settings;

import std;

import vw.core;
import vw.world;

export namespace vw::gfx {

enum class render_mode : uint8 { lit, wireframe };

inline constexpr std::array<std::string_view, 2> render_mode_names{"lit", "wireframe"};

enum class present_pace : uint8 { unbound, display, matched, capped };

inline constexpr std::array<std::string_view, 4> present_pace_names{
    "unbound", "display", "matched", "capped"
};

struct present_settings {
    present_pace pace = present_pace::unbound;
    float32 capped_hz = 240.0f;
};

enum class quality_tier : uint8 { minimal, low, medium, high, ultra };

inline constexpr std::array<std::string_view, 5> quality_tier_names{
    "minimal", "low", "medium", "high", "ultra"
};

inline constexpr quality_tier default_quality = quality_tier::high;

// см. docs/architecture/rendering.md#пресеты-качества
struct quality_preset {
    ecs::residency_shells shells;
    float32 render_scale;
    int32 grass_radius_columns;
    bool bloom;
    uint32 store_cache_tiles;
    float32 shadow_distance;
    float32 fog_near_share;

    [[nodiscard]] constexpr auto view_distance_columns() const -> uint32 {
        return static_cast<uint32>(shells.visible.radius);
    }
};

inline constexpr std::array<quality_preset, quality_tier_names.size()> quality_presets{{
    {
        .shells =
            {.near      = {.radius = 2, .half_height = 2},
             .visible   = {.radius = 6, .half_height = 3},
             .far_tiles = 4},
        .render_scale         = 0.5F,
        .grass_radius_columns = 1,
        .bloom                = false,
        .store_cache_tiles    = 24,
        .shadow_distance      = 288.0F,
        .fog_near_share       = 0.6F,
    },
    {
        .shells =
            {.near      = {.radius = 2, .half_height = 2},
             .visible   = {.radius = 8, .half_height = 3},
             .far_tiles = 4},
        .render_scale         = 0.67F,
        .grass_radius_columns = 1,
        .bloom                = false,
        .store_cache_tiles    = 32,
        .shadow_distance      = 384.0F,
        .fog_near_share       = 0.6F,
    },
    {
        .shells =
            {.near      = {.radius = 3, .half_height = 3},
             .visible   = {.radius = 10, .half_height = 4},
             .far_tiles = 6},
        .render_scale         = 0.85F,
        .grass_radius_columns = 2,
        .bloom                = true,
        .store_cache_tiles    = 48,
        .shadow_distance      = 416.0F,
        .fog_near_share       = 0.6F,
    },
    {
        .shells =
            {.near      = {.radius = 3, .half_height = 3},
             .visible   = {.radius = 12, .half_height = 6},
             .far_tiles = 8},
        .render_scale         = 1.0F,
        .grass_radius_columns = 2,
        .bloom                = true,
        .store_cache_tiles    = 64,
        .shadow_distance      = 416.0F,
        .fog_near_share       = 0.5F,
    },
    {
        .shells =
            {.near      = {.radius = 3, .half_height = 3},
             .visible   = {.radius = 16, .half_height = 8},
             .far_tiles = 12},
        .render_scale         = 1.0F,
        .grass_radius_columns = 3,
        .bloom                = true,
        .store_cache_tiles    = 96,
        .shadow_distance      = 800.0F,
        .fog_near_share       = 0.6F,
    },
}};

[[nodiscard]] constexpr auto preset_of(
    quality_tier tier
) -> const quality_preset& {
    return quality_presets[static_cast<std::size_t>(tier)];
}

[[nodiscard]] constexpr auto name_of(
    quality_tier tier
) -> std::string_view {
    return quality_tier_names[static_cast<std::size_t>(tier)];
}

[[nodiscard]] constexpr auto find_quality(
    std::string_view name
) -> std::optional<quality_tier> {
    for (std::size_t tier = 0; tier < quality_tier_names.size(); ++tier) {
        if (quality_tier_names[tier] == name) {
            return static_cast<quality_tier>(tier);
        }
    }
    return std::nullopt;
}

enum class key_light : uint8 { sun, moon };

struct directional_light_settings {
    vec3f direction{0.0f, -1.0f, 0.0f};
    vec3f color{1.f, 1.f, 1.f};
    float32 intensity{1.0f};

    float32 wrap{0.5f};

    key_light source = key_light::sun;
};

[[nodiscard]] constexpr auto smooth_ramp(
    float32 low, float32 high, float32 value
) -> float32 {
    const float32 t = std::clamp((value - low) / (high - low), 0.0f, 1.0f);
    return t * t * (3.0f - (2.0f * t));
}

[[nodiscard]] constexpr auto directional_radiance(
    const directional_light_settings& light
) -> vec3f {
    const float32 elevation = -light.direction.y;

    if (light.source == key_light::moon) {
        const float32 rise = light.intensity * smooth_ramp(0.0f, 0.2f, elevation);
        return {light.color.x * rise, light.color.y * rise, light.color.z * rise};
    }

    const float32 day      = smooth_ramp(0.2f, 0.4f, elevation);
    const float32 twilight = smooth_ramp(0.0f, 0.2f, elevation) * (1.0f - day);
    const float32 lit      = light.intensity * day;
    const float32 glow     = light.intensity * 0.3f * twilight;
    return {
        (light.color.x * lit) + glow,
        (light.color.y * lit) + (0.5f * glow),
        (light.color.z * lit) + (0.2f * glow),
    };
}

struct sky_settings {
    bool enabled = false;
    vec3f sun{};
    vec3f moon{};
    vec3f horizon{};
    vec3f zenith{};
    vec3f glow{};
    vec3f band{};
    float32 stars = 0.0F;
};

struct ambient_settings {
    vec3f sky{0.34f, 0.42f, 0.52f};
    vec3f ground{0.16f, 0.14f, 0.13f};
    float32 strength{1.15f};

    float32 ao_strength = 0.6f;
    float32 ao_curve    = 1.0f;

    float32 convex_strength = 0.35f;
    float32 convex_curve    = 2.0f;

    vec3f cave{0.004f, 0.0045f, 0.006f};
    float32 cave_reach = 6.0f;

    float32 sky_curve = 1.0f;

    float32 sun_curve = 2.0f;
};

struct tonemap_settings {
    float32 exposure = 1.3f;

    float32 white_point = 1.75f;
};

[[nodiscard]] inline auto display_from_scene(
    const vec3f& scene, const tonemap_settings& tonemap
) -> vec3f {
    const float32 white_squared = tonemap.white_point * tonemap.white_point;

    const auto channel = [&](float32 value) -> float32 {
        const float32 exposed = value * tonemap.exposure;
        return exposed * (1.0f + (exposed / white_squared)) / (1.0f + exposed);
    };

    return {channel(scene.x), channel(scene.y), channel(scene.z)};
}

[[nodiscard]] inline auto scene_from_display(
    const vec3f& display, const tonemap_settings& tonemap
) -> vec3f {
    const float32 white_squared = tonemap.white_point * tonemap.white_point;

    const auto channel = [&](float32 value) -> float32 {
        const float32 gap = 1.0f - value;
        const float32 exposed =
            0.5f * white_squared * (std::sqrt((gap * gap) + (4.0f * value / white_squared)) - gap);
        return exposed / tonemap.exposure;
    };

    return {channel(display.x), channel(display.y), channel(display.z)};
}

struct bloom_settings {
    bool enabled      = true;
    float32 intensity = 1.0f;
};

enum class debug_view : uint32 {
    off = 0,
    ambient_occlusion,
    normals,
    sky_light,
    convexity,
    occupancy,
    sun_light,
    state,
    material_id,
    overdraw,
    motion,
    sun_shadow,
    source_light,
    point_light,
    point_shadow,
};

inline constexpr std::array<std::string_view, 15> debug_view_names{
    "off",
    "ambient occlusion",
    "normals",
    "sky light",
    "convexity",
    "occupancy",
    "sun-light",
    "state",
    "material",
    "overdraw",
    "motion",
    "sun shadow",
    "source light",
    "point light",
    "point shadow",
};

static_assert(debug_view_names.size() == static_cast<std::size_t>(debug_view::point_shadow) + 1);

inline constexpr float32 overdraw_view_full_scale = 8.0f;

enum class occlusion_mode : uint32 {
    off   = 0,
    cull  = 1,
    check = 2,
};

struct occlusion_settings {
    occlusion_mode mode    = occlusion_mode::cull;
    int32 thickness_voxels = 8;
    int32 most_steps       = 16;
};

struct shading_parts {
    bool corners      = true;
    bool sky_light    = true;
    bool point_lights = true;

    static constexpr uint32 skips_corners      = 1U << 0U;
    static constexpr uint32 skips_sky_light    = 1U << 1U;
    static constexpr uint32 skips_point_lights = 1U << 2U;

    [[nodiscard]] constexpr auto skips() const -> uint32 {
        return (corners ? 0U : skips_corners) | (sky_light ? 0U : skips_sky_light) |
            (point_lights ? 0U : skips_point_lights);
    }
};

struct lamp_light_settings {
    vec3f color{1.0f, 0.86f, 0.62f};
    float32 intensity{1.0f};

    float32 glow{1.0f};
};

struct fog_settings {
    vec3f color{0.1f, 0.1f, 0.1f};
    float32 near_distance{256.0f};
    float32 far_distance{512.0f};
    bool enabled{true};
    float32 detail_share{0.5f};
    bool fades_details{true};

    [[nodiscard]] auto detail_near() const -> float32 {
        return enabled && fades_details ? near_distance : std::numeric_limits<float32>::max();
    }

    [[nodiscard]] auto detail_far() const -> float32 {
        return enabled && fades_details ?
            near_distance + (std::max(far_distance - near_distance, 1.0f) * detail_share) :
            std::numeric_limits<float32>::max();
    }
};

struct grass_settings {
    bool enabled         = true;
    int32 radius_columns = 2;
    float32 fade_share   = 0.7F;
};

struct wind_settings {
    vec2f direction          = {0.8F, 0.6F};
    float32 speed            = 1.6F;
    float32 grass_bend       = 1.5F;
    float32 leaf_sway_voxels = 0.12F;
};

}  // namespace vw::gfx
