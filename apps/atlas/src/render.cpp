module vw.atlas;

import std;
import vw.core;
import vw.game.worldgen;
import vw.world.content;
import vw.gfx.image;

namespace vw::atlas {

namespace {

constexpr color ink{16, 29, 42};
constexpr color paper{255, 245, 206};
constexpr color entrance{255, 93, 72};
constexpr color halls{255, 204, 120};
constexpr color tunnel{105, 232, 248};
constexpr color trunk{23, 76, 62};

auto mix(
    color a, color b, int32 weight
) -> color {
    const auto channel = [weight](uint8 l, uint8 r) {
        return static_cast<uint8>((l * (256 - weight) + r * weight) / 256);
    };
    return {channel(a.r(), b.r()), channel(a.g(), b.g()), channel(a.b(), b.b())};
}

constexpr std::array region_colors{
    color{94, 177, 177},
    color{214, 137, 102},
    color{150, 143, 199},
    color{134, 183, 118},
    color{224, 183, 98},
    color{101, 158, 203},
    color{212, 129, 157},
    color{112, 188, 153},
    color{208, 160, 119},
    color{133, 162, 200},
    color{189, 186, 115},
    color{176, 134, 182},
    color{104, 169, 141}
};

auto region_palette(
    const map_snapshot& map
) -> std::vector<color> {
    const auto& layout = map.relief->get_regions();
    std::vector<color> palette;
    const auto add = [&](content::region_id id, color shade) {
        if (id >= palette.size())
            palette.resize(static_cast<std::size_t>(id) + 1);
        palette[id] = shade;
    };
    const auto layer = map.request.layer;
    if (layer == map_layer::rings) {
        for (const auto& cell : layout.cells())
            add(cell.id, ring_color(cell.address.ring, map.stats.outer_ring));
    } else if (layer == map_layer::difficulty) {
        for (const auto& region : layout.regions())
            add(region.id, ring_color(region.difficulty, map.stats.outer_ring));
    } else if (layer == map_layer::cells || layer == map_layer::regions ||
               layer == map_layer::neighbours) {
        for (const auto& region : layout.regions()) {
            std::array<int32, region_colors.size()> contrast;
            contrast.fill(std::numeric_limits<int32>::max());
            const auto avoid = [&](content::region_id id) {
                if (id >= palette.size() || palette[id].is_empty())
                    return;
                const auto other = palette[id];
                for (std::size_t i = 0; i < contrast.size(); ++i) {
                    const int32 r = region_colors[i].r() - other.r();
                    const int32 g = region_colors[i].g() - other.g();
                    const int32 b = region_colors[i].b() - other.b();
                    contrast[i]   = std::min(contrast[i], r * r + g * g + b * b);
                }
            };
            const auto each = [&](const game::region_info& info, const auto& visit) {
                if (layer == map_layer::cells) {
                    for (const auto id : info.members)
                        visit(id);
                } else {
                    visit(info.id);
                }
            };
            for (const auto neighbour : region.neighbours)
                if (const auto* other = layout.info(neighbour))
                    each(*other, avoid);
            each(region, [&](content::region_id id) {
                const auto best = std::ranges::max_element(contrast);
                add(id, region_colors[static_cast<std::size_t>(best - contrast.begin())]);
                avoid(id);
            });
        }
    }
    return palette;
}

class drawing {
public:
    explicit drawing(
        const map_snapshot& map
    )
        : view_{map.request}, size_{view_.pixels()} {
        image_.width  = static_cast<uint32>(size_.x);
        image_.height = static_cast<uint32>(size_.y);
        image_.pixels.resize(static_cast<std::size_t>(size_.x) * size_.y * 4);
        std::array<color, 256> palette{};
        for (std::size_t i = 0; i < map.relief->biomes().size(); ++i)
            palette[i] = biome_color(game::biome_name(map.relief->biomes()[i]));
        const auto& catalog = default_voxel_catalog().colors;
        const auto regions  = region_palette(map);
        const bool primary  = view_.layer == map_layer::cells || view_.layer == map_layer::rings;
        const bool owners   = view_.layer == map_layer::regions ||
            view_.layer == map_layer::difficulty || view_.layer == map_layer::neighbours;
        const bool relief = view_.layer == map_layer::regions || view_.layer == map_layer::biomes ||
            view_.layer == map_layer::height;
        for (int32 z = 0; z < size_.y; ++z) {
            for (int32 x = 0; x < size_.x; ++x) {
                const vec2i pixel{x, z};
                const auto& value = map.at(pixel);
                const auto& left  = x > 0 ? map.at({x - 1, z}) : value;
                const auto& above = z > 0 ? map.at({x, z - 1}) : value;
                const auto p      = view_.point(pixel);
                color shade       = ink;
                if (value.region != content::void_region) {
                    switch (view_.layer) {
                        case map_layer::cells:
                        case map_layer::regions:
                        case map_layer::neighbours:
                        case map_layer::rings:
                        case map_layer::difficulty: {
                            const auto id = primary ? value.primary : value.region;
                            shade         = id < regions.size() ?
                                        regions[id] :
                                        region_colors[id % region_colors.size()];
                            if (view_.layer == map_layer::neighbours)
                                shade = mix(shade, ink, 94);
                            break;
                        }
                        case map_layer::height:
                            shade = height_color(value.height);
                            break;
                        case map_layer::biomes:
                            shade = palette[value.biome];
                            break;
                        case map_layer::materials:
                            shade = catalog.get(value.surface.color).value;
                            break;
                        case map_layer::vegetation:
                            shade = value.cover ? color{157, 195, 114} : color{207, 194, 163};
                            break;
                    }
                    if (relief) {
                        const auto slope = std::clamp(
                            ((value.height - left.height) + (value.height - above.height)) * 22 /
                                view_.scale,
                            -68,
                            58
                        );
                        shade = mix(shade, slope < 0 ? ink : paper, std::abs(slope));
                    }
                    if ((owners && (left.region != value.region || above.region != value.region)) ||
                        (primary &&
                         (left.primary != value.primary || above.primary != value.primary)))
                        shade = ink;
                    if (view_.slice_y || view_.floor)
                        shade = mix(shade, ink, 205);
                }
                constexpr int32 side = content::tile_side_voxels;
                const auto grid_line = [&](int32 axis) {
                    return content::tile_floor_div(axis, side) !=
                        content::tile_floor_div(axis - view_.scale, side);
                };
                if (view_.grid && (grid_line(p.x) || grid_line(p.y)))
                    shade = mix(shade, paper, 67);
                put_(pixel, shade);
            }
        }
        if (view_.layer == map_layer::vegetation && !view_.floor) {
            for (const auto tree : map.trees)
                disc_(view_.pixel_of(tree), 2 / view_.scale, trunk);
        }
        if ((primary || owners) && !view_.floor && !view_.slice_y)
            centres_(map.relief->get_regions(), primary);
        if (view_.caves && !view_.floor) {
            for (const auto& object : map.objects)
                if (object.kind == game::cave_object)
                    cave_(object);
        }
        if (view_.structures || view_.floor) {
            for (const auto& object : map.objects)
                if (object.kind != game::cave_object)
                    structure_(object);
        }
        if (view_.start && !view_.floor) {
            const auto c = view_.pixel_of({});
            disc_(c, 7, ink);
            disc_(c, 5, paper);
            disc_(c, 3, ink);
            for (int32 i = 7; i <= 11; ++i) {
                for (const vec2i d : {vec2i{0, 1}, vec2i{0, -1}, vec2i{1, 0}, vec2i{-1, 0}})
                    put_(c + d * i, paper);
            }
        }
    }

    auto take() -> gfx::image_rgba {
        return std::move(image_);
    }

private:
    auto put_(
        vec2i pixel, color shade
    ) -> void {
        if (pixel.x < 0 || pixel.y < 0 || pixel.x >= size_.x || pixel.y >= size_.y)
            return;
        auto* target =
            image_.pixels.data() + (static_cast<std::size_t>(pixel.y) * size_.x + pixel.x) * 4;
        target[0] = shade.r();
        target[1] = shade.g();
        target[2] = shade.b();
        target[3] = 255;
    }

    auto disc_(
        vec2i centre, int32 radius, color shade
    ) -> void {
        for (int32 z = -radius; z <= radius; ++z)
            for (int32 x = -radius; x <= radius; ++x)
                if (x * x + z * z <= radius * radius)
                    put_(centre + vec2i{x, z}, shade);
    }

    auto link_(
        vec2i a, vec2i b, int32 radius, color shade
    ) -> void {
        if (std::max(a.x, b.x) < -radius || std::min(a.x, b.x) >= size_.x + radius ||
            std::max(a.y, b.y) < -radius || std::min(a.y, b.y) >= size_.y + radius)
            return;
        const auto delta  = b - a;
        const int32 steps = std::max({std::abs(delta.x), std::abs(delta.y), 1});
        for (int32 i = 0; i <= steps; ++i)
            disc_(a + delta * i / steps, radius, shade);
    }

    auto centres_(
        const game::region_layout& layout, bool primary
    ) -> void {
        const bool small = view_.scale > 12;
        if (view_.layer == map_layer::neighbours) {
            const int32 width = view_.scale > 4 ? 0 : 1;
            for (const auto radius : {width + 1, width}) {
                for (const auto& region : layout.regions()) {
                    const auto* from = layout.cell_info(region.id);
                    if (!from)
                        continue;
                    const auto a = view_.pixel_of(from->centre);
                    for (const auto neighbour : region.neighbours) {
                        if (neighbour <= region.id || !layout.info(neighbour))
                            continue;
                        const auto* to = layout.cell_info(neighbour);
                        if (to)
                            link_(
                                a, view_.pixel_of(to->centre), radius, radius == width ? paper : ink
                            );
                    }
                }
            }
        }
        const int32 radius = small ? 3 : 5;
        for (const auto& cell : layout.cells()) {
            const bool owner = cell.id == cell.owner;
            if (!primary && !owner)
                continue;
            const auto point = view_.pixel_of(cell.centre);
            if (point.x < -radius || point.x >= size_.x + radius || point.y < -radius ||
                point.y >= size_.y + radius)
                continue;
            disc_(point, radius, ink);
            disc_(point, radius - 1, paper);
            if (owner)
                disc_(point, radius - 2, ink);
        }
    }

    auto project_(
        vec3i point
    ) const -> vec2i {
        return view_.pixel_of({point.x, point.z});
    }
    auto crosses_(
        int32 low, int32 high
    ) const -> bool {
        return !view_.slice_y || (low <= *view_.slice_y && high >= *view_.slice_y);
    }

    auto box_(
        const content::plan_box& box, color shade, bool fill
    ) -> void {
        if (!crosses_(box.low.y, box.high.y))
            return;
        const auto a = project_(box.low);
        const auto b = project_(box.high);
        for (int32 x = a.x; x <= b.x; ++x) {
            put_({x, a.y}, shade);
            put_({x, b.y}, shade);
        }
        for (int32 z = a.y + 1; z < b.y; ++z) {
            put_({a.x, z}, shade);
            put_({b.x, z}, shade);
            if (fill)
                for (int32 x = a.x + 1; x < b.x; ++x)
                    put_({x, z}, shade);
        }
    }

    auto floor_(
        const game::dungeon_layout& dungeon, int32 index
    ) -> void {
        if (index >= dungeon.floors)
            return;
        const auto& parts = view_.parts;
        const int32 y     = dungeon.floor_y(index);
        if (parts.passages)
            for (std::size_t i = 0; i < dungeon.passages.size(); ++i) {
                const auto& passage = dungeon.passages[i];
                if (passage.low.y == y && !dungeon.is_step(i))
                    box_(passage, halls, true);
            }
        for (const auto& room : dungeon.rooms) {
            if (room.floor != index)
                continue;
            if (room.kind == game::room_kind::treasury && parts.treasure)
                box_(room.bounds, {255, 174, 55}, true);
            else if (room.kind == game::room_kind::heart && parts.heart)
                box_(room.bounds, entrance, true);
            else if (parts.rooms)
                box_(room.bounds, paper, true);
        }
        if (parts.stairs)
            for (const auto& stairs : dungeon.stairs) {
                if (stairs.floor != index && stairs.floor != index + 1)
                    continue;
                for (std::size_t i = 0; i < stairs.step_count; ++i)
                    box_(dungeon.passages[stairs.first_passage + i], tunnel, true);
                disc_(project_(stairs.floor == index ? stairs.bottom : stairs.top), 1, ink);
            }
    }

    auto structure_(
        const content::placed_object& obj
    ) -> void {
        if (!crosses_(obj.bounds.low.y, obj.bounds.high.y))
            return;
        const auto shade   = structure_color(obj.kind);
        const auto dungeon = game::unpack_dungeon(obj);
        if (view_.floor) {
            if (dungeon)
                floor_(*dungeon, *view_.floor);
            return;
        }
        if (dungeon && view_.slice_y) {
            for (const auto& passage : dungeon->passages)
                box_(passage, halls, true);
            for (const auto& room : dungeon->rooms)
                box_(room.bounds, room.kind == game::room_kind::heart ? entrance : paper, true);
            return;
        }
        box_(obj.bounds, ink, false);
        const auto mid     = dungeon ?
                project_(dungeon->entrance) :
                project_(obj.bounds.low + (obj.bounds.high - obj.bounds.low) / 2);
        const int32 radius = obj.kind == game::dungeon_object ? 7 : 4;
        for (int32 dz = -radius - 1; dz <= radius + 1; ++dz) {
            const auto dx = radius + 1 - std::abs(dz);
            for (int32 x = -dx; x <= dx; ++x)
                put_(mid + vec2i{x, dz}, std::abs(x) == dx ? ink : shade);
        }
    }

    auto cave_(
        const content::placed_object& obj
    ) -> void {
        if (!crosses_(obj.bounds.low.y, obj.bounds.high.y))
            return;
        const auto network = game::unpack_network(obj);
        if (!network)
            return;
        for (const auto& passage : network->passages) {
            for (std::size_t i = 0; i < passage.path.size(); ++i) {
                const auto from  = passage.path[i ? i - 1 : 0];
                const auto to    = passage.path[i];
                const auto delta = to - from;
                const int32 steps =
                    std::max({std::abs(delta.x), std::abs(delta.y), std::abs(delta.z), 1});
                for (int32 j = 0; j <= steps; ++j) {
                    const auto p = from + delta * j / steps;
                    if (crosses_(p.y, p.y + passage.height - 1))
                        disc_(project_(p), passage.radius / view_.scale, tunnel);
                }
            }
            if (passage.from == game::cave_passage::open_sky && !passage.path.empty() &&
                !view_.slice_y) {
                const auto pos = project_(passage.path.front());
                disc_(pos, 3, ink);
                disc_(pos, 2, tunnel);
            }
        }
        for (const auto& room : network->rooms) {
            if (crosses_(room.floor.y, room.floor.y + room.height - 1))
                disc_(project_(room.floor), std::max(1, room.radius / view_.scale), tunnel);
        }
    }

    map_request view_;
    vec2i size_;
    gfx::image_rgba image_;
};
}  // namespace

auto structure_color(
    std::string_view kind
) -> color {
    if (kind == game::cave_object)
        return tunnel;
    if (kind == game::dungeon_object)
        return entrance;
    if (kind == game::shrine_object)
        return {255, 216, 103};
    if (kind == game::altar_object)
        return paper;
    if (kind == game::finale_object)
        return {246, 138, 209};
    if (kind == game::graveyard_object)
        return {186, 173, 226};
    return {193, 202, 210};
}

auto biome_color(
    std::string_view name
) -> color {
    if (name == "desert")
        return {241, 197, 108};
    if (name == "plains")
        return {174, 202, 116};
    if (name == "marsh")
        return {78, 161, 158};
    if (name == "steppe")
        return {216, 157, 72};
    if (name == "hills")
        return {102, 164, 92};
    if (name == "forest")
        return {36, 105, 82};
    if (name == "badlands")
        return {193, 97, 68};
    if (name == "mountains")
        return {140, 144, 167};
    if (name == "alpine")
        return {225, 237, 240};
    return paper;
}

auto height_color(
    int32 height
) -> color {
    constexpr std::array levels{
        color{46, 96, 116},
        color{61, 145, 128},
        color{142, 184, 106},
        color{214, 199, 123},
        color{200, 144, 100},
        color{150, 107, 96},
        color{190, 184, 176},
        color{246, 247, 246}
    };
    const auto h = std::clamp(height, 0, 111);
    const auto i = static_cast<std::size_t>(h / 16);
    return mix(levels[i], levels[i + 1], (h % 16) * 16);
}

auto ring_color(
    float64 ring, int32 outer_ring
) -> color {
    constexpr std::array stops{
        color{39, 133, 149},
        color{123, 194, 143},
        color{242, 217, 115},
        color{236, 132, 72},
        color{181, 59, 91}
    };
    const auto fraction = std::clamp(ring / std::max(1, outer_ring), 0.0, 1.0);
    const auto step     = fraction * static_cast<float64>(stops.size() - 1);
    const auto index    = std::min(static_cast<std::size_t>(step), stops.size() - 2);
    const auto weight =
        static_cast<int32>(std::lround((step - static_cast<float64>(index)) * 256.0));
    return mix(stops[index], stops[index + 1], weight);
}

auto render_map(
    const map_snapshot& map
) -> gfx::image_rgba {
    return drawing{map}.take();
}

auto save_map(
    const std::filesystem::path& path, const gfx::image_rgba& image
) -> std::expected<void, std::string> {
    auto bytes = gfx::encode_png(image);
    if (!bytes)
        return std::unexpected("PNG encoding failed");
    if (const auto write = fs::write_bytes(path, *bytes, fs::write_mode::replace); !write)
        return std::unexpected(write.error().describe());
    return {};
}

}  // namespace vw::atlas
