module vw.game.worldgen;

import std;
import vw.core;
import vw.world.content;
import vw.world;

namespace vw::game {

overworld_tile_builder::overworld_tile_builder(
    terrain_params p, world_settings settings
)
    : overworld_tile_builder{std::make_shared<const relief_noise>(std::move(p), settings)} {}

overworld_tile_builder::overworld_tile_builder(
    std::shared_ptr<const relief_noise> relief
)
    : relief_{std::move(relief)}, flora_{relief_} {}

auto overworld_tile_builder::patches_near_(
    const ecs::terrain_context& ctx
) -> patch_list {
    constexpr int32 margin = 64;
    const int32 side       = column_profile::size * std::max(ctx.voxels_per_cell, 1);
    const vec2i low{(ctx.cx * side) - margin, (ctx.cz * side) - margin};
    const vec2i high = low + vec2i{side + (2 * margin), side + (2 * margin)};
    patch_list near;
    for (const auto& plan : ctx.plans) {
        for (const auto& patch : plan->ground) {
            if (patch.low.x - patch.blend <= high.x && patch.high.x + patch.blend >= low.x &&
                patch.low.y - patch.blend <= high.y && patch.high.y + patch.blend >= low.y) {
                near.push_back(patch);
            }
        }
    }
    return near;
}

auto overworld_tile_builder::level_ground_(
    column_shape shape, int32 wx, int32 wz, ground_patches patches
) -> column_shape {
    if (shape.is_void()) {
        return shape;
    }
    for (const auto& patch : patches) {
        if (!patch.level) {
            continue;
        }
        const float32 distance = patch.distance_to(wx, wz);
        const float32 reach    = static_cast<float32>(patch.blend) + 1.0F;
        if (distance >= reach) {
            continue;
        }
        const auto share = static_cast<float32>(smoothstep(0.0, 1.0, 1.0 - (distance / reach)));
        shape.height     = std::lerp(shape.height, static_cast<float32>(*patch.level), share);
        shape.surface    = static_cast<int32>(std::floor(shape.height));
        shape.bottom     = std::min(shape.bottom, shape.surface);
    }
    return shape;
}

auto overworld_tile_builder::build_column(
    ecs::terrain_context& ctx
) const -> void {
    constexpr int32 s = 64;

    if (ctx.voxels_per_cell == 1 && relief_->settings().region_radius) {
        constexpr int32 step = ::vw::content::region_cell_voxels;
        static_assert(s % step == 0);
        const auto tile  = ::vw::content::tile_of_column({ctx.cx, ctx.cz});
        const auto field = relief_->region_field_of(tile);
        bool land        = false;
        for (int32 z = 0; z < s && !land; z += step) {
            for (int32 x = 0; x < s; x += step) {
                if (field->region_at((ctx.cx * s) + x, (ctx.cz * s) + z) !=
                    ::vw::content::void_region) {
                    land = true;
                    break;
                }
            }
        }
        if (!land) {
            return;
        }
    }

    const patch_list patches = patches_near_(ctx);
    const auto profile = sample_column_(ctx.cx, ctx.cz, std::max(ctx.voxels_per_cell, 1), patches);

    auto floor_div = [](int32 a, int32 b) -> int32 { return a >= 0 ? a / b : (a - b + 1) / b; };

    if (profile.min_bottom > profile.max_surface) {
        return;
    }

    int32 min_cy = floor_div(profile.cell_of(profile.min_bottom), s);
    int32 max_cy = floor_div(profile.cell_of(profile.max_surface), s);

    std::vector<placed_plant> plants;
    if (relief_->params().plants && profile.voxels_per_cell == 1) {
        plants = flora_.plants_near(ctx.cx, ctx.cz, patches);
    }
    for (const placed_plant& plant : plants) {
        max_cy = std::max(max_cy, floor_div(plant.root.y + plant.shape->max.y - 1, s));
    }
    const plant_footing footing = footing_of_(ctx.cx, ctx.cz, profile, plants);

    const int32 bottom_cell = profile.cell_of(relief_->params().world_bottom_y);
    const auto solid_rock   = [&](int32 cy) -> std::optional<voxel> {
        if (profile.voxels_per_cell != 1 || profile.any_void) {
            return std::nullopt;
        }
        const int32 y0 = cy * s;
        const int32 y1 = y0 + s - 1;
        if (y0 < bottom_cell || y0 <= profile.max_bottom || y1 >= profile.min_rock ||
            relief_->rock_color_at(y0) != relief_->rock_color_at(y1)) {
            return std::nullopt;
        }
        return voxel{relief_->rock_color_at(y0)};
    };
    for (int32 cy = max_cy; cy >= min_cy; --cy) {
        if (const auto rock = solid_rock(cy)) {
            ctx.solid.push_back({.y = cy, .value = *rock});
        } else {
            build_chunk_(ctx, cy, profile, plants, footing);
        }
    }
}

auto overworld_tile_builder::sample_column_(
    int32 cx, int32 cz, int32 voxels_per_cell, ground_patches patches
) const -> column_profile {
    constexpr int32 s = column_profile::size;
    constexpr int32 a = column_profile::apron;
    constexpr int32 p = column_profile::page;

    column_profile profile{};
    profile.voxels_per_cell = voxels_per_cell;
    profile.max_surface     = std::numeric_limits<int32>::lowest();
    profile.min_bottom      = std::numeric_limits<int32>::max();

    std::array<uint8, column_profile::stride * column_profile::stride> biomes{};
    std::array<uint8, column_profile::stride * column_profile::stride> neighbours{};
    std::array<float32, column_profile::stride * column_profile::stride> shares{};
    std::array<int32, column_profile::stride * column_profile::stride> bottoms{};

    for (int32 i = 0; i < column_profile::stride; ++i) {
        for (int32 j = 0; j < column_profile::stride; ++j) {
            const int32 wx           = ((cx * s) + i - a) * voxels_per_cell;
            const int32 wz           = ((cz * s) + j - a) * voxels_per_cell;
            const column_shape shape = level_ground_(relief_->shape_at(wx, wz), wx, wz, patches);
            const int32 cell         = (i * column_profile::stride) + j;
            profile.surface[cell]    = shape.surface;
            profile.height[cell]     = shape.height;
            biomes[cell]             = shape.biome;
            neighbours[cell]         = shape.neighbour;
            shares[cell]             = shape.tone_share;
            bottoms[cell]            = shape.bottom;
        }
    }

    profile.page_min_rock.fill(std::numeric_limits<int32>::max());
    profile.page_max_surface.fill(std::numeric_limits<int32>::lowest());
    profile.page_min_bottom.fill(std::numeric_limits<int32>::max());
    profile.page_max_bottom.fill(std::numeric_limits<int32>::lowest());

    for (int32 x = 0; x < s; ++x) {
        for (int32 z = 0; z < s; ++z) {
            const int32 cell = column_profile::ring_index(x, z);
            const column_shape shape{
                .surface    = profile.surface[cell],
                .bottom     = bottoms[cell],
                .height     = profile.height[cell],
                .biome      = biomes[cell],
                .neighbour  = neighbours[cell],
                .tone_share = shares[cell],
            };
            const int32 page            = ((x / p) * column_profile::pages) + (z / p);
            profile.bottom[(x * s) + z] = shape.bottom;
            if (shape.is_void()) {
                profile.any_void              = true;
                profile.page_max_bottom[page] = std::numeric_limits<int32>::max();
                continue;
            }

            const float32 slope =
                relief_noise::slope_between(
                    profile.height[column_profile::ring_index(x - 1, z)],
                    shape.height,
                    profile.height[column_profile::ring_index(x + 1, z)],
                    profile.height[column_profile::ring_index(x, z - 1)],
                    profile.height[column_profile::ring_index(x, z + 1)]
                ) /
                static_cast<float32>(voxels_per_cell);

            const column_paint paint = relief_->paint_at(
                ((cx * s) + x) * voxels_per_cell, ((cz * s) + z) * voxels_per_cell, shape, slope
            );
            profile.paint[(x * s) + z] = paint;

            profile.page_min_rock[page] =
                std::min(profile.page_min_rock[page], shape.surface - paint.depth());
            profile.page_max_surface[page] =
                std::max(profile.page_max_surface[page], shape.surface);
            profile.page_min_bottom[page] = std::min(profile.page_min_bottom[page], shape.bottom);
            profile.page_max_bottom[page] = std::max(profile.page_max_bottom[page], shape.bottom);

            profile.max_surface = std::max(profile.max_surface, shape.surface);
            profile.min_bottom  = std::min(profile.min_bottom, shape.bottom);
            profile.max_bottom  = std::max(profile.max_bottom, shape.bottom);
            profile.min_rock    = std::min(profile.min_rock, shape.surface - paint.depth());
        }
    }

    return profile;
}

// см. docs/architecture/world.md#мировая-сетка
auto overworld_tile_builder::cover_of_(
    const ecs::terrain_context&,
    int32 chunk_y,
    const column_profile& profile,
    const ::vw::content::model_draft& voxels,
    const plant_footing& footing
) const -> ::vw::content::cover_layer {
    constexpr int32 s = 64;

    if (profile.voxels_per_cell != 1 || ((chunk_y + 1) * s) <= profile.min_rock) {
        return ::vw::content::cover_layer{};
    }

    const int32 base_y = chunk_y * s;
    std::vector<::vw::content::cover_layer::entry> entries;

    for (int32 x = 0; x < s; ++x) {
        for (int32 z = 0; z < s; ++z) {
            const uint8 form = profile.paint[(x * s) + z].cover;
            if (form == 0 || footing.test(static_cast<std::size_t>((x * s) + z))) {
                continue;
            }
            const int32 surface = profile.surface[column_profile::ring_index(x, z)];
            const int32 local_y = surface - base_y;
            if (local_y < 0 || local_y >= s || profile.bottom[(x * s) + z] > surface) {
                continue;
            }
            if (voxels.read().voxel_at({x, local_y, z}).is_empty()) {
                continue;
            }
            if (local_y + 1 < s && !voxels.read().voxel_at({x, local_y + 1, z}).is_empty()) {
                continue;
            }
            entries.push_back({.support = vec3i{x, local_y, z}, .form = form});
        }
    }

    return ::vw::content::cover_layer{entries};
}

auto overworld_tile_builder::build_chunk_(
    ecs::terrain_context& ctx,
    int32 chunk_y,
    const column_profile& profile,
    std::span<const placed_plant> plants,
    const plant_footing& footing
) const -> void {
    constexpr int32 s = 64;

    const int32 voxels_per_cell = profile.voxels_per_cell;

    auto voxels =
        ::vw::content::model_draft::create(
            {s, s, s}, relief_->params().world_units_per_voxel * voxels_per_cell
        )
            .value();

    constexpr int32 p  = column_profile::page;
    constexpr int32 pn = column_profile::pages;

    const int32 base_y      = chunk_y * s;
    const int32 bottom_cell = profile.cell_of(relief_->params().world_bottom_y);

    for (int32 py = 0; py < pn; ++py) {
        const int32 y0 = base_y + (py * p);
        const int32 y1 = y0 + p - 1;

        if (y1 < bottom_cell) {
            continue;
        }

        const bool one_rock = y0 >= bottom_cell &&
            relief_->rock_color_at(y0 * voxels_per_cell) ==
                relief_->rock_color_at((y1 * voxels_per_cell) + voxels_per_cell - 1);

        for (int32 px = 0; px < pn; ++px) {
            for (int32 pz = 0; pz < pn; ++pz) {
                const int32 page = (px * pn) + pz;

                if (y0 > profile.cell_of(profile.page_max_surface[page]) ||
                    y1 < profile.cell_of(profile.page_min_bottom[page])) {
                    continue;
                }

                if (one_rock && y0 > profile.cell_of(profile.page_max_bottom[page]) &&
                    ((y1 * voxels_per_cell) + voxels_per_cell - 1) < profile.page_min_rock[page]) {
                    voxels.fill_page({px, py, pz}, relief_->rock_color_at(y0 * voxels_per_cell))
                        .value();
                    continue;
                }

                for (int32 lx = 0; lx < p; ++lx) {
                    const int32 x = (px * p) + lx;

                    for (int32 lz = 0; lz < p; ++lz) {
                        const int32 z = (pz * p) + lz;

                        const int32 surface = profile.surface[column_profile::ring_index(x, z)];
                        const int32 floor   = profile.bottom[(x * s) + z];
                        if (floor > surface) {
                            continue;
                        }
                        const column_paint& paint = profile.paint[(x * s) + z];

                        const int32 surface_cell = profile.cell_of(surface);

                        const int32 top = std::min(surface_cell, y1);
                        const int32 bottom =
                            std::max(y0, std::max(bottom_cell, profile.cell_of(floor)));

                        for (int32 cell_y = bottom; cell_y <= top; ++cell_y) {
                            const int32 wy =
                                cell_y == surface_cell ? surface : cell_y * voxels_per_cell;

                            voxels
                                .set_voxel(
                                    {x, cell_y - base_y, z}, relief_->color_at(wy, surface, paint)
                                )
                                .value();
                        }
                    }
                }
            }
        }
    }

    plant_chunk_(voxels, vec3i{ctx.cx * s, base_y, ctx.cz * s}, plants);

    voxels.compact_pages();

    const vec3i coord{ctx.cx, chunk_y, ctx.cz};
    auto cover = cover_of_(ctx, chunk_y, profile, voxels, footing);
    ctx.chunks.push_back({coord, std::move(voxels), std::move(cover)});
}

auto overworld_tile_builder::footing_of_(
    int32 cx, int32 cz, const column_profile& profile, std::span<const placed_plant> plants
) -> plant_footing {
    constexpr int32 s = column_profile::size;

    plant_footing footing;
    for (const placed_plant& plant : plants) {
        for (const plant_voxel& v : plant.shape->voxels) {
            const vec3i at = plant.root + v.offset;
            const int32 x  = at.x - (cx * s);
            const int32 z  = at.z - (cz * s);
            if (x < 0 || z < 0 || x >= s || z >= s) {
                continue;
            }
            if (at.y == profile.surface[column_profile::ring_index(x, z)] + 1) {
                footing.set(static_cast<std::size_t>((x * s) + z));
            }
        }
    }
    return footing;
}

// см. docs/architecture/world.md#мировая-сетка
auto overworld_tile_builder::plant_chunk_(
    ::vw::content::model_draft& voxels, vec3i base, std::span<const placed_plant> plants
) -> void {
    constexpr int32 s = column_profile::size;

    for (const bool wood_pass : {false, true}) {
        for (const placed_plant& plant : plants) {
            const vec3i lo = plant.root + plant.shape->min - base;
            const vec3i hi = plant.root + plant.shape->max - base;
            if (hi.x <= 0 || hi.y <= 0 || hi.z <= 0 || lo.x >= s || lo.y >= s || lo.z >= s) {
                continue;
            }
            for (const plant_voxel& v : plant.shape->voxels) {
                if ((v.look.material == material_ids::wood) != wood_pass) {
                    continue;
                }
                const vec3i at = plant.root + v.offset - base;
                if (at.x < 0 || at.y < 0 || at.z < 0 || at.x >= s || at.y >= s || at.z >= s) {
                    continue;
                }
                const voxel here = voxels.read().voxel_at(at);
                const bool open  = here.is_empty() || here.material == material_ids::leaves ||
                    (wood_pass && here.material == material_ids::wood);
                if (open) {
                    voxels.set_voxel(at, v.look).value();
                }
            }
        }
    }
}

}  // namespace vw::game
