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

auto region_color(
    content::region_id id
) -> color {
    constexpr std::array colors{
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
    const auto cell = game::region_registry::cell_of(id).value_or(vec2i{});
    return colors[static_cast<std::size_t>((cell.x * 3 + cell.y * 5 + 1300) % 13)];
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
                        case map_layer::regions:
                            shade = region_color(value.region);
                            break;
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
                    if (view_.layer != map_layer::materials &&
                        view_.layer != map_layer::vegetation) {
                        const auto slope = std::clamp(
                            ((value.height - left.height) + (value.height - above.height)) * 22 /
                                view_.scale,
                            -68,
                            58
                        );
                        shade = mix(shade, slope < 0 ? ink : paper, std::abs(slope));
                    }
                    if (view_.layer == map_layer::regions &&
                        (left.region != value.region || above.region != value.region))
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
