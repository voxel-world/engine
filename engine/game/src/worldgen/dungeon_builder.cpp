module vw.game.worldgen;

import std;
import vw.core;
import vw.world.content;
import vw.world;

namespace vw::game {

namespace {

using ::vw::content::placed_object;
using ::vw::content::plan_box;

constexpr int32 side = ::vw::content::stored_chunk_side;
constexpr voxel masonry{color_ids::gray[6], material_ids::stone};
constexpr voxel trim{color_ids::gray[12], material_ids::stone};
constexpr voxel basalt{color_ids::gray[3], material_ids::stone};
constexpr voxel gold{color_ids::amber[8], material_ids::sandstone};
constexpr voxel amber_lamp{color_ids::amber[12], material_ids::lamp};
constexpr voxel red_lamp{color_ids::red[10], material_ids::lamp};

struct solid_box {
    plan_box box;
    voxel fill;
};

class masonry_shape final : public ecs::object_shape {
public:
    auto add(
        vec3i low, vec3i high, voxel fill
    ) -> void {
        parts_.push_back({{.low = low, .high = high}, fill});
    }

    auto point(
        vec3i at, voxel fill
    ) -> void {
        add(at, at, fill);
    }

    [[nodiscard]] auto touches(
        vec3i chunk
    ) const -> bool override {
        const vec3i low  = chunk * side;
        const vec3i high = low + vec3i{side - 1};
        return std::ranges::any_of(parts_, [&](const solid_box& part) {
            return part.box.meets(low, high);
        });
    }

    auto fill(
        ecs::terrain_chunk_draft& chunk
    ) const -> void override {
        const vec3i corner = chunk.coord * side;
        const vec3i last   = corner + vec3i{side - 1};
        for (const auto& [box, fill] : parts_) {
            if (!box.meets(corner, last)) {
                continue;
            }
            const vec3i low =
                vec3i{
                    std::max(box.low.x, corner.x),
                    std::max(box.low.y, corner.y),
                    std::max(box.low.z, corner.z)
                } -
                corner;
            const vec3i high =
                vec3i{
                    std::min(box.high.x, last.x),
                    std::min(box.high.y, last.y),
                    std::min(box.high.z, last.z)
                } -
                corner;
            if (!chunk.cover.empty()) {
                static_cast<void>(chunk.cover.clear_box(low, high));
            }
            for (int32 y = low.y; y <= high.y; ++y) {
                for (int32 z = low.z; z <= high.z; ++z) {
                    for (int32 x = low.x; x <= high.x; ++x) {
                        static_cast<void>(chunk.voxels.set_voxel({x, y, z}, fill));
                    }
                }
            }
        }
    }

private:
    std::vector<solid_box> parts_;
};

auto gate(
    masonry_shape& shape, vec3i base, voxel light
) -> void {
    for (const int32 x : {-4, 4}) {
        shape.add(base + vec3i{x - 1, 0, -1}, base + vec3i{x + 1, 5, 1}, masonry);
        shape.add(base + vec3i{x - 1, 0, -1}, base + vec3i{x + 1, 1, 1}, basalt);
        shape.add(base + vec3i{x, 2, -1}, base + vec3i{x, 4, -1}, trim);
        shape.point(base + vec3i{x, 3, -2}, light);
    }
    shape.add(base + vec3i{-6, 6, -1}, base + vec3i{6, 6, 1}, trim);
    shape.add(base + vec3i{-4, 7, -1}, base + vec3i{4, 7, 1}, masonry);
    shape.add(base + vec3i{-2, 8, -1}, base + vec3i{2, 8, 1}, basalt);
    shape.point(base + vec3i{0, 7, -1}, light);
}

auto chamber(
    masonry_shape& shape, const plan_box& bounds
) -> void {
    shape.add(bounds.low - vec3i{1}, bounds.high + vec3i{1}, masonry);
    shape.add(
        bounds.low - vec3i{1}, {bounds.high.x + 1, bounds.low.y - 1, bounds.high.z + 1}, trim
    );
}

auto make_dungeon(
    masonry_shape& shape, const dungeon_layout& layout
) -> void {
    for (const auto& room : layout.rooms) {
        chamber(shape, room.bounds);
    }
    for (const auto& passage : layout.passages) {
        chamber(shape, passage);
    }
    for (const auto& room : layout.rooms) {
        const auto box = room.bounds;
        shape.add(box.low, box.high, {});
        const vec3i centre = (box.low + box.high) / 2;
        const voxel light  = room.kind == room_kind::heart ? red_lamp : amber_lamp;
        for (const int32 x : {box.low.x, box.high.x}) {
            for (const int32 z : {box.low.z, box.high.z}) {
                shape.add({x, box.low.y, z}, {x, box.high.y, z}, basalt);
                shape.point({x, box.low.y + 2, z}, light);
            }
        }
        shape.point({centre.x, box.high.y + 1, centre.z}, light);
        if (room.kind == room_kind::treasury || room.kind == room_kind::heart) {
            const vec3i base{centre.x, box.low.y - 1, centre.z};
            shape.add(base - vec3i{2, 0, 2}, base + vec3i{2, 0, 2}, gold);
            shape.point(base, light);
        }
    }
    int32 index = 0;
    for (const auto& box : layout.passages) {
        shape.add(box.low, box.high, {});
        if (index++ % 5 == 0) {
            const vec3i middle = (box.low + box.high) / 2;
            shape.point({middle.x, box.high.y + 1, middle.z}, amber_lamp);
        }
    }
    const auto at = layout.entrance;
    shape.add(at - vec3i{2, 0, 1}, at + vec3i{2, 4, 0}, {});
    gate(shape, at, red_lamp);
}

auto surface_structure(
    masonry_shape& shape, const placed_object& object
) -> void {
    const vec3i at{
        std::midpoint(object.bounds.low.x, object.bounds.high.x),
        object.kind == dungeon_site_object ?
            object.bounds.high.y - dungeon_layout::facade_height :
            object.bounds.low.y + 1,
        std::midpoint(object.bounds.low.z, object.bounds.high.z)
    };
    if (object.kind == dungeon_site_object) {
        for (int32 x = -6; x <= 6; ++x) {
            shape.point(at + vec3i{x, -1, (x / 3) % 2}, x % 3 == 0 ? red_lamp : terrain::crystal);
        }
    } else if (object.kind == graveyard_object) {
        for (int32 x = -6; x <= 6; x += 4) {
            for (int32 z = -4; z <= 4; z += 4) {
                shape.add(at + vec3i{x, 0, z}, at + vec3i{x, 1, z}, trim);
                shape.add(at + vec3i{x, -1, z + 1}, at + vec3i{x, -1, z + 2}, basalt);
            }
        }
        gate(shape, at - vec3i{0, 0, 6}, amber_lamp);
    } else if (object.kind == ruins_object) {
        shape.add(at + vec3i{-8, 0, -7}, at + vec3i{-7, 2, 7}, masonry);
        shape.add(at + vec3i{-6, 0, 6}, at + vec3i{5, 1, 7}, masonry);
        for (int32 x = -7; x <= 5; x += 4) {
            const int32 h = 2 + static_cast<int32>((object.seed >> (x + 7)) & 3U);
            shape.add(at + vec3i{x, 0, 6}, at + vec3i{x + 1, h, 7}, trim);
        }
    } else if (object.kind == finale_object) {
        shape.add(at - vec3i{15, 1, 15}, at + vec3i{15, -1, 15}, basalt);
        shape.add(at - vec3i{13, 1, 13}, at + vec3i{13, -1, 13}, trim);
        for (int32 z : {-15, 15}) {
            gate(shape, at + vec3i{0, 0, z}, red_lamp);
        }
    } else if (object.kind == shrine_object) {
        shape.add(at - vec3i{8, 1, 8}, at + vec3i{8, -1, 8}, trim);
        for (int32 z : {-6, 0, 6}) {
            gate(shape, at + vec3i{0, 0, z}, amber_lamp);
        }
        shape.add(at + vec3i{-6, 6, -7}, at + vec3i{6, 6, 7}, masonry);
    } else if (object.kind == altar_object) {
        shape.add(at - vec3i{6, 1, 6}, at + vec3i{6, -1, 6}, basalt);
        shape.add(at - vec3i{5, 1, 5}, at + vec3i{5, -1, 5}, trim);
        shape.add(at + vec3i{-1, 0, 3}, at + vec3i{1, 0, 4}, gold);
        shape.point(at + vec3i{0, 1, 3}, amber_lamp);
    }
}

class surface_builder final : public ecs::object_builder {
public:
    [[nodiscard]] auto shape_of(
        const placed_object& object
    ) const -> std::shared_ptr<const ecs::object_shape> override {
        auto shape = std::make_shared<masonry_shape>();
        surface_structure(*shape, object);
        return shape;
    }
};

}  // namespace

auto dungeon_builder::shape_of(
    const placed_object& object
) const -> std::shared_ptr<const ecs::object_shape> {
    auto layout = unpack_dungeon(object);
    if (!layout) {
        return nullptr;
    }
    auto shape = std::make_shared<masonry_shape>();
    make_dungeon(*shape, *layout);
    return shape;
}

auto add_structure_builders(
    ecs::object_registry& registry
) -> void {
    registry.add(std::string{dungeon_object}, std::make_shared<const dungeon_builder>());
    const auto surface = std::make_shared<const surface_builder>();
    for (const auto kind :
         {altar_object,
          shrine_object,
          finale_object,
          graveyard_object,
          ruins_object,
          dungeon_site_object}) {
        registry.add(std::string{kind}, surface);
    }
}

}  // namespace vw::game
