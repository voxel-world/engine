module vw.atlas;

import std;
import vw.core;
import vw.game.worldgen;
import vw.world.content;
import vw.game.world_options;

namespace vw::atlas {

namespace {

auto integer(
    std::string_view value
) -> std::optional<int32> {
    int32 result      = 0;
    const auto end    = value.data() + value.size();
    const auto parsed = std::from_chars(value.data(), end, result);
    if (parsed.ec != std::errc{} || parsed.ptr != end)
        return std::nullopt;
    return result;
}

auto pair_of(
    std::string_view value, char separator
) -> std::optional<vec2i> {
    const auto split = value.find(separator);
    if (split == value.npos)
        return std::nullopt;
    const auto x = integer(value.substr(0, split));
    const auto z = integer(value.substr(split + 1));
    if (!x || !z)
        return std::nullopt;
    return vec2i{*x, *z};
}

auto overlays(
    std::string_view names, map_request& request
) -> bool {
    if (names.empty())
        return false;
    for (const auto word : names | std::views::split(',')) {
        const std::string_view name{word};
        if (name == "structures")
            request.structures = true;
        else if (name == "caves")
            request.caves = true;
        else if (name == "grid")
            request.grid = true;
        else if (name == "start")
            request.start = true;
        else
            return false;
    }
    return true;
}

}  // namespace

auto parse_options(
    std::span<char*> arguments
) -> std::expected<options, std::string> {
    auto world = game::world_options_from(
        arguments, {.settings = {.region_radius = 2, .prototype = true}, .file = VW_ATLAS_SETTINGS}
    );
    if (!world)
        return std::unexpected(world.error());
    options out{.world = std::move(*world)};
    auto& request          = out.request;
    bool explicit_overlays = false;
    for (const std::string_view arg : arguments) {
        const auto split = arg.find('=');
        const auto key   = arg.substr(0, split);
        const auto value = split == arg.npos ? std::string_view{} : arg.substr(split + 1);
        const auto error = [&] {
            return std::unexpected(std::format("Invalid argument '{}'. See --help.", arg));
        };
        if (arg == "--stats") {
            request.statistics = true;
            continue;
        }
        if (value.empty())
            return error();
        if (key == "--settings" || key == "--seed" || key == "--region-radius")
            continue;
        if (key == "--png")
            out.png = value;
        else if (key == "--center" || key == "--probe") {
            const auto point = pair_of(value, ',');
            if (!point || point->x < -world_side / 2 || point->y < -world_side / 2 ||
                point->x >= world_side / 2 || point->y >= world_side / 2)
                return error();
            if (key == "--probe")
                out.probes.push_back(*point);
            else
                request.centre = *point;
        } else if (key == "--size") {
            const auto size = pair_of(value, 'x');
            if (!size || size->x < 1 || size->y < 1 || size->x > world_side || size->y > world_side)
                return error();
            request.size = *size;
            out.fit      = false;
        } else if (key == "--scale") {
            const auto scale = integer(value);
            if (!scale || *scale <= 0 || *scale > world_side)
                return error();
            request.scale  = *scale;
            out.auto_scale = false;
        } else if (key == "--floor") {
            const auto floor = integer(value);
            if (!floor || *floor < 1 || *floor > 6)
                return error();
            request.floor      = *floor - 1;
            request.structures = true;
        } else if (key == "--slice-y") {
            request.slice_y = integer(value);
            if (!request.slice_y ||
                *request.slice_y < content::world_chunk_min_y * content::stored_chunk_side ||
                *request.slice_y >= (content::world_chunk_max_y + 1) * content::stored_chunk_side)
                return error();
        } else if (key == "--layer") {
            const auto it = std::ranges::find(layer_names, value);
            if (it == layer_names.end())
                return error();
            request.layer = static_cast<map_layer>(it - layer_names.begin());
        } else if (key == "--overlays") {
            explicit_overlays = true;
            if (!overlays(value, request))
                return error();
        } else
            return error();
    }
    if (request.floor && (request.slice_y || request.caves))
        return std::unexpected("--floor cannot be combined with --slice-y or cave overlays");
    if (request.slice_y && !request.structures && !request.caves)
        request.structures = request.caves = true;
    if (out.png.empty() && !explicit_overlays &&
        out.world.settings.region_radius.value_or(3) <= 2 && !request.slice_y)
        request.structures = true;
    if (!out.png.empty()) {
        std::error_code ec;
        if (std::filesystem::equivalent(out.png, out.world.file, ec))
            return std::unexpected("PNG would overwrite the settings file");
    }
    return out;
}

auto overview_size(
    const game::terrain_params& terrain, game::world_settings settings
) -> int32 {
    if (settings.prototype)
        return game::region_overview_size(terrain, settings);
    if (!settings.region_radius)
        return world_side;
    const auto span = terrain.region_spacing_voxels *
            (static_cast<float32>(*settings.region_radius) * 2.0F + 2.25F) +
        2.0F * terrain.region_warp_voxels;
    const auto tiles = static_cast<int32>(std::ceil(span / content::tile_side_voxels));
    return std::clamp(tiles, 1, content::world_tiles_side) * content::tile_side_voxels;
}

auto fit_request(
    const options& args, const game::terrain_params& terrain
) -> std::expected<map_request, std::string> {
    auto view = args.request;
    if (args.fit) {
        const auto side = overview_size(terrain, args.world.settings);
        view.size       = {side, side};
        view.fit_regions =
            args.world.settings.prototype && args.world.settings.region_radius.has_value();
        view.auto_scale = args.auto_scale;
    }
    if (args.auto_scale)
        view.scale = std::max(1, (std::max(view.size.x, view.size.y) + 1023) / 1024);
    if (!view.valid())
        return std::unexpected(
            "Invalid map bounds or image over 4096 pixels per side. Increase --scale."
        );
    return view;
}

auto read_settings(
    const game::world_options& world
) -> std::expected<game::terrain_params, std::string> {
    return game::load_terrain_settings(world.file, default_voxel_catalog(), world.base());
}

auto map_request::visible_size() const -> vec2i {
    if (canvas.x <= 0 || canvas.y <= 0)
        return size;
    const auto expand = [](int32 side, int32 to, int32 from) {
        const auto span = (static_cast<int64>(side) * to + from - 1) / from;
        return static_cast<int32>(std::min<int64>(span, (limit_pixels - 2) * world_side));
    };
    return {
        std::max(size.x, expand(size.y, canvas.x, canvas.y)),
        std::max(size.y, expand(size.x, canvas.y, canvas.x))
    };
}

auto map_request::window_raster() const -> map_request {
    if (canvas.x <= 0 || canvas.y <= 0)
        return *this;
    auto view          = *this;
    const auto visible = visible_size();
    const auto longest = std::max(visible.x, visible.y);
    if (longest > limit_pixels) {
        constexpr int32 usable = limit_pixels - 2;
        view.scale             = std::max(scale, (longest + usable - 1) / usable);
    }
    const auto align = [&](int32 v, int32 span) {
        const auto first = v - (span + 1) / 2;
        const auto start = content::tile_floor_div(first, view.scale) * view.scale;
        return 2 * (v - start);
    };
    view.size = {align(centre.x, visible.x), align(centre.y, visible.y)};
    return view;
}

auto map_request::pixels() const -> vec2i {
    return {(size.x + scale - 1) / scale, (size.y + scale - 1) / scale};
}
auto map_request::corner() const -> vec2i {
    return centre - vec2i{size.x / 2, size.y / 2};
}
auto map_request::point(
    vec2i pixel
) const -> vec2i {
    return corner() + pixel * scale;
}
auto map_request::pixel_of(
    vec2i point
) const -> vec2i {
    const auto relative = point - corner();
    return {content::tile_floor_div(relative.x, scale), content::tile_floor_div(relative.y, scale)};
}
auto map_request::valid() const -> bool {
    const auto inside = [](int32 value) {
        return value >= -world_side / 2 && value < world_side / 2;
    };
    const int32 limit = canvas.x > 0 && canvas.y > 0 ? limit_pixels * world_side : world_side;
    return static_cast<std::size_t>(layer) < layer_names.size() &&
        (!floor || (!slice_y && *floor >= 0 && *floor < 6)) && inside(centre.x) &&
        inside(centre.y) && size.x > 0 && size.y > 0 && size.x <= limit && size.y <= limit &&
        scale > 0 && scale <= world_side && pixels().x <= limit_pixels &&
        pixels().y <= limit_pixels;
}
auto map_request::detailed() const -> bool {
    return layer == map_layer::materials || layer == map_layer::vegetation;
}
auto map_request::needs_plans() const -> bool {
    return floor.has_value() || caves || structures || statistics || layer == map_layer::vegetation;
}

}  // namespace vw::atlas
