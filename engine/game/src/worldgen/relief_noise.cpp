module vw.game.worldgen;

import std;
import vw.core;
import vw.world.content;
import vw.world;

namespace vw::game {

namespace {

auto next_relief_instance() -> uint64 {
    static std::atomic<uint64> next{1};
    return next.fetch_add(1, std::memory_order_relaxed);
}

}  // namespace

// см. docs/architecture/world.md#мировая-сетка
auto relief_noise::slope_between(
    float32 west, float32 here, float32 east, float32 north, float32 south
) -> float32 {
    const float32 across = std::min(std::abs(here - west), std::abs(east - here));
    const float32 along  = std::min(std::abs(here - north), std::abs(south - here));
    return std::max(across, along);
}

relief_noise::relief_noise(
    terrain_params p
)
    : params_(p)
    , biomes_(p.biomes.empty() ? default_biomes() : p.biomes)
    , noise_(p.seed)
    , regions_(
          region_map::params{
              .seed           = p.seed,
              .spacing_voxels = p.region_spacing_voxels,
              .jitter         = p.region_jitter,
              .warp_voxels    = p.region_warp_voxels,
              .warp_frequency = p.region_warp_frequency,
          },
          p.island ? region_rule::home_island : region_rule::seamless_land
      )
    , instance_{next_relief_instance()} {}

auto relief_noise::region_field_of(
    ::vw::content::tile_coord tile
) const -> std::shared_ptr<const region_field> {
    std::shared_ptr<region_field_slot> slot;
    {
        const std::scoped_lock lock{region_fields_mutex_};
        auto& held = region_fields_[tile];
        if (!held) {
            held = std::make_shared<region_field_slot>();
            region_field_order_.push_back(tile);
            while (region_field_order_.size() > kept_region_fields) {
                region_fields_.erase(region_field_order_.front());
                region_field_order_.pop_front();
            }
        }
        slot = held;
    }
    const std::scoped_lock lock{slot->mutex};
    if (!slot->field) {
        slot->field = std::make_shared<const region_field>(regions_.field(tile));
    }
    return slot->field;
}

// см. docs/architecture/world.md#мировая-сетка
auto relief_noise::climate_at(
    float64 x, float64 z
) const -> biome_point {
    const auto& tuning = params_;

    const float64 rf = tuning.relief_warp_frequency;
    const float64 px =
        x + (noise_.fractal((x * rf) + 5.2, (z * rf) + 1.3, 2) * tuning.relief_warp_voxels);
    const float64 pz =
        z + (noise_.fractal((x * rf) + 9.7, (z * rf) + 6.1, 2) * tuning.relief_warp_voxels);

    const float64 lf     = tuning.landscape_frequency;
    const float64 relief = std::clamp((noise_.fractal(px * lf, pz * lf, 3) * 0.9) + 0.5, 0.0, 1.0);

    const float64 mf = tuning.moisture_frequency;

    return {
        .noise    = &noise_,
        .x        = px,
        .z        = pz,
        .relief   = relief,
        .moisture = unit_noise(noise_.fractal((px * mf) + 201.0, (pz * mf) + 301.0, 2)),
    };
}

// см. docs/architecture/world.md#мировая-сетка
auto relief_noise::relief_at(
    float64 x, float64 z
) const -> relief_sample {
    constexpr float64 weight_floor = 0.02;

    const biome_point at = climate_at(x, z);
    const float64 blend  = std::max(0.01, static_cast<float64>(params_.biome_blend));
    const float64 toning = std::max(0.01, static_cast<float64>(params_.tone_blend));

    std::array<float64, 256> distances{};
    float64 nearest    = std::numeric_limits<float64>::max();
    float64 runner_up  = std::numeric_limits<float64>::max();
    std::size_t best   = 0;
    std::size_t second = 0;

    for (std::size_t index = 0; index < biomes_.size(); ++index) {
        const biome_climate& climate = climate_of(biomes_[index]);

        const float64 dr = at.relief - climate.relief;
        const float64 dm = at.moisture - climate.moisture;
        distances[index] = (dr * dr) + (dm * dm);
        if (distances[index] < nearest) {
            runner_up = nearest;
            second    = best;
            nearest   = distances[index];
            best      = index;
        } else if (distances[index] < runner_up) {
            runner_up = distances[index];
            second    = index;
        }
    }

    const float64 strongest = std::exp(-nearest / (blend * blend));
    float64 height          = 0.0;
    float64 total           = 0.0;
    for (std::size_t index = 0; index < biomes_.size(); ++index) {
        const float64 weight =
            std::exp(-distances[index] / (blend * blend)) - (weight_floor * strongest);
        if (weight <= 0.0) {
            continue;
        }
        height += weight * height_of(biomes_[index], at);
        total += weight;
    }

    float32 tone_share = 0.0F;
    if (second != best) {
        const float64 own   = std::exp(-nearest / (toning * toning));
        const float64 other = std::exp(-runner_up / (toning * toning));
        tone_share          = static_cast<float32>(other / (own + other));
    }

    return {
        .height     = total > 0.0 ? height / total : height_of(biomes_[best], at),
        .biome      = static_cast<uint8>(best),
        .neighbour  = static_cast<uint8>(second),
        .tone_share = tone_share,
    };
}

auto relief_noise::biome_at(
    int32 wx, int32 wz
) const -> const terrain_biome& {
    return biomes_[shape_at(wx, wz).biome];
}

auto relief_noise::shape_at(
    int32 wx, int32 wz
) const -> column_shape {
    const auto x = static_cast<float64>(wx);
    const auto z = static_cast<float64>(wz);

    const ::vw::content::tile_coord tile{
        ::vw::content::tile_floor_div(wx, ::vw::content::tile_side_voxels),
        ::vw::content::tile_floor_div(wz, ::vw::content::tile_side_voxels),
    };
    thread_local uint64 held_owner = 0;
    thread_local ::vw::content::tile_coord held_tile{};
    thread_local std::shared_ptr<const region_field> held_field;
    if (held_owner != instance_ || held_tile != tile || !held_field) {
        held_field = region_field_of(tile);
        held_owner = instance_;
        held_tile  = tile;
    }

    const ::vw::content::region_id region = held_field->region_at(wx, wz);
    const region_kind kind                = regions_.registry().describe(region).kind;

    const float64 jf = params_.island_jag_frequency;
    const float64 jag =
        noise_.fractal((x * jf) + 133.0, (z * jf) + 77.0, 2) * params_.island_jag_voxels;
    const float64 inside =
        kind == region_kind::empty ? -1.0 : held_field->edge_distance(x, z) + jag;

    const relief_sample relief = relief_at(x, z);
    const float64 height       = relief.height;
    const auto surface         = static_cast<int32>(std::floor(height));
    if (inside < 0.0) {
        return {
            .surface    = surface,
            .bottom     = surface + 1,
            .height     = static_cast<float32>(height),
            .biome      = relief.biome,
            .neighbour  = relief.neighbour,
            .tone_share = relief.tone_share,
        };
    }

    const int32 base =
        kind == region_kind::island ? params_.island_bottom_y : params_.world_bottom_y;
    const float64 taper = std::clamp(
        inside / std::max(1.0, static_cast<float64>(params_.island_taper_voxels)), 0.0, 1.0
    );
    const float64 depth = static_cast<float64>(params_.island_min_thickness) +
        (taper * taper * static_cast<float64>(surface - base));

    return {
        .surface    = surface,
        .bottom     = std::max(params_.world_bottom_y, surface - static_cast<int32>(depth)),
        .height     = static_cast<float32>(height),
        .biome      = relief.biome,
        .neighbour  = relief.neighbour,
        .tone_share = relief.tone_share,
    };
}

// см. docs/architecture/world.md#мировая-сетка
auto relief_noise::paint_at(
    int32 wx, int32 wz, const column_shape& shape, float32 slope
) const -> column_paint {
    column_facts column{
        .noise   = &noise_,
        .x       = static_cast<float64>(wx),
        .z       = static_cast<float64>(wz),
        .surface = shape.surface,
        .slope   = slope,
    };
    if (shape.tone_share > 0.0F && shape.neighbour != shape.biome) {
        lend_tones(biomes_[shape.neighbour], column);
        column.neighbour_share = shape.tone_share;
    }
    return paint_of(biomes_[shape.biome], column);
}

auto relief_noise::rock_color_at(
    int32 wy
) const -> color_id {
    if (wy < (params_.world_bottom_y + params_.bedrock_thickness)) {
        return terrain::bedrock;
    }
    if (wy < params_.rock_bottom_y) {
        return terrain::stone_deep[0];
    }
    if (wy < params_.rock_deep_y) {
        return terrain::stone_deep[2];
    }
    return terrain::stone_deep[4];
}

auto relief_noise::color_at(
    int32 wy, int32 surface, const column_paint& paint
) const -> voxel {
    return paint.at(surface - wy).value_or(voxel{rock_color_at(wy)});
}

auto relief_noise::surface_height_at(
    int32 wx, int32 wz
) const -> std::optional<int32> {
    const column_shape shape = shape_at(wx, wz);
    if (shape.is_void()) {
        return std::nullopt;
    }
    return shape.surface;
}

auto relief_noise::surface_color_at(
    int32 wx, int32 wz
) const -> std::optional<color_id> {
    const column_shape shape = shape_at(wx, wz);
    if (shape.is_void()) {
        return std::nullopt;
    }
    const float32 slope = slope_between(
        shape_at(wx - 1, wz).height,
        shape.height,
        shape_at(wx + 1, wz).height,
        shape_at(wx, wz - 1).height,
        shape_at(wx, wz + 1).height
    );
    return color_at(shape.surface, shape.surface, paint_at(wx, wz, shape, slope)).color;
}

}  // namespace vw::game
