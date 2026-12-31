#include <catch2/catch_test_macros.hpp>

import std;
import vw.core;
import vw.world.content;
import vw.world;
import vw.game.worldgen;
import vw.testing;

using namespace vw;
using namespace vw::game;

namespace {

constexpr world_settings prototype{.seed = 42, .region_radius = 1, .prototype = true};

class dungeon_walk {
public:
    dungeon_walk(
        testing::planned_terrain& world, content::plan_box box
    )
        : box_{box}
        , size_{box.high - box.low + vec3i{1}}
        , cells_(static_cast<std::size_t>(size_.x * size_.y * size_.z)) {
        constexpr int32 side = content::stored_chunk_side;
        for (int32 z = content::tile_floor_div(box.low.z, side);
             z <= content::tile_floor_div(box.high.z, side);
             ++z) {
            for (int32 x = content::tile_floor_div(box.low.x, side);
                 x <= content::tile_floor_div(box.high.x, side);
                 ++x) {
                auto column = world.column({x, z});
                for (int32 y = content::tile_floor_div(box.low.y, side);
                     y <= content::tile_floor_div(box.high.y, side);
                     ++y) {
                    const auto* chunk = column.chunk_at(y, ecs::default_world_units_per_voxel);
                    REQUIRE(chunk);
                    const auto voxels = chunk->voxels.read();
                    const vec3i low   = chunk->coord * side;
                    const vec3i high  = low + vec3i{side - 1};
                    for (int32 wy = std::max(low.y, box.low.y); wy <= std::min(high.y, box.high.y);
                         ++wy) {
                        for (int32 wz = std::max(low.z, box.low.z);
                             wz <= std::min(high.z, box.high.z);
                             ++wz) {
                            for (int32 wx = std::max(low.x, box.low.x);
                                 wx <= std::min(high.x, box.high.x);
                                 ++wx) {
                                const vec3i at{wx, wy, wz};
                                const auto value   = voxels.voxel_at(at - low);
                                cells_[index_(at)] = value.is_empty() ? air : solid;
                                if (value.material == material_ids::lamp) {
                                    ++lights_;
                                }
                            }
                        }
                    }
                }
            }
        }
        REQUIRE(lights_ > 0);
    }

    auto visit(
        vec3i start
    ) -> void {
        REQUIRE(standing_(start));
        std::ranges::replace(cells_, reached, air);
        cells_[index_(start)] = reached;
        std::vector<vec3i> queue{start};
        for (std::size_t i = 0; i < queue.size(); ++i) {
            const vec3i at = queue[i];
            for (const vec3i way :
                 {vec3i{1, 0, 0}, vec3i{-1, 0, 0}, vec3i{0, 0, 1}, vec3i{0, 0, -1}}) {
                for (int32 rise : {-1, 0, 1}) {
                    const vec3i next = at + way + vec3i{0, rise, 0};
                    if (standing_(next) && !visited(next)) {
                        cells_[index_(next)] = reached;
                        queue.push_back(next);
                    }
                }
            }
        }
    }

    [[nodiscard]] auto visited(
        vec3i at
    ) const -> bool {
        return box_.meets(at, at) && cells_[index_(at)] == reached;
    }

private:
    enum state : uint8 { air, solid, reached };

    [[nodiscard]] auto index_(
        vec3i at
    ) const -> std::size_t {
        const auto local = at - box_.low;
        return static_cast<std::size_t>((local.y * size_.z + local.z) * size_.x + local.x);
    }

    [[nodiscard]] auto standing_(
        vec3i at
    ) const -> bool {
        constexpr vec3i up{0, 1, 0};
        return at.y > box_.low.y && at.y + 2 <= box_.high.y && box_.meets(at, at) &&
            cells_[index_(at - up)] == solid && cells_[index_(at)] != solid &&
            cells_[index_(at + up)] != solid && cells_[index_(at + up + up)] != solid;
    }

    content::plan_box box_;
    vec3i size_;
    std::vector<state> cells_;
    int32 lights_ = 0;
};

}  // namespace

TEST_CASE(
    "prototype structures reserve six sites and avoid cave volumes", "[world][structures]"
) {
    const auto levels = overworld_levels(prototype_terrain(), prototype);
    std::map<std::string, std::size_t, std::less<>> totals;
    for (int32 z = -1; z <= 1; ++z) {
        for (int32 x = -1; x <= 1; ++x) {
            const auto id    = region_registry::id_of({x, z});
            const auto plan  = levels.planner->plan(id);
            const auto saved = content::encode_region_plan(plan);
            REQUIRE(content::decode_region_plan(saved).value() == plan);
            REQUIRE(content::encode_region_plan(levels.planner->plan(id)) == saved);
            for (const auto& object : plan.objects) {
                ++totals[object.kind];
                if (object.kind == cave_object) {
                    continue;
                }
                REQUIRE(levels.objects.shape_of(object));
                const auto box       = object.bounds;
                constexpr int32 cell = content::region_cell_voxels;
                for (int32 cz = content::tile_floor_div(box.low.z, cell);
                     cz <= content::tile_floor_div(box.high.z, cell);
                     ++cz) {
                    for (int32 cx = content::tile_floor_div(box.low.x, cell);
                         cx <= content::tile_floor_div(box.high.x, cell);
                         ++cx) {
                        REQUIRE(levels.layout->region_at({cx, cz}) == id);
                    }
                }
                for (const auto& other : plan.objects) {
                    if (&other != &object) {
                        CHECK_FALSE(other.bounds.meets(box.low, box.high));
                    }
                }
            }
        }
    }
    CHECK(totals[std::string{altar_object}] == 1);
    CHECK(totals[std::string{shrine_object}] == 1);
    CHECK(totals[std::string{finale_object}] == 1);
    CHECK(totals[std::string{dungeon_object}] == 2);
    CHECK(totals[std::string{dungeon_site_object}] == 4);
}

TEST_CASE(
    "prototype dungeon stairs connect both floors on assembled voxels in both directions",
    "[world][structures]"
) {
    testing::planned_terrain world{prototype_terrain(), prototype};
    const auto region   = world.region(region_registry::id_of({0, 0}));
    const auto& objects = region->plan->objects;
    const auto entry    = std::ranges::find(objects, dungeon_object, &content::placed_object::kind);
    REQUIRE(entry != objects.end());
    const auto layout = unpack_dungeon(*entry);
    REQUIRE(layout);
    for (const int32 floor : {0, 1}) {
        const auto count = std::ranges::count(layout->rooms, floor, &dungeon_room::floor);
        CHECK(count >= 4);
        CHECK(count <= 6);
    }
    dungeon_walk walk{world, entry->bounds};
    const vec3i outside = layout->entrance - vec3i{0, 0, 3};
    walk.visit(outside);
    CHECK(walk.visited(layout->entrance));
    CHECK(walk.visited(layout->heart));
    for (const auto& room : layout->rooms) {
        const auto box = room.bounds;
        const vec3i centre{
            std::midpoint(box.low.x, box.high.x), box.low.y, std::midpoint(box.low.z, box.high.z)
        };
        CHECK(walk.visited(centre));
    }
    walk.visit(layout->heart);
    CHECK(walk.visited(outside));
}

TEST_CASE(
    "prototype dungeon geometry is independent of chunk order on tile seams", "[world][structures]"
) {
    content::placed_object object{
        .kind = std::string{dungeon_object}, .seed = 0xFFFFU, .bounds = dungeon_bounds({0, 21, 0})
    };
    const auto layout = unpack_dungeon(object);
    REQUIRE(layout);
    REQUIRE(layout->rooms.size() == 12);
    const auto shape = dungeon_builder{}.shape_of(object);
    REQUIRE(shape);
    constexpr int32 side = content::stored_chunk_side;
    const auto build     = [&](int32 cx) {
        ecs::terrain_column_draft column{.coord = {cx, 0}};
        auto* chunk = column.chunk_at(0, ecs::default_world_units_per_voxel);
        REQUIRE(chunk);
        chunk->voxels.fill(voxel{color_ids::gray[7]}).value();
        REQUIRE(shape->touches(chunk->coord));
        shape->fill(*chunk);
        return std::move(chunk->voxels);
    };
    const auto right = build(0);
    const auto left  = build(-1);
    const auto again = build(0);
    for (const auto& passage : layout->passages) {
        if (passage.low.z <= 0 || passage.low.y < 1 || passage.low.x != passage.high.x) {
            continue;
        }
        const int32 x = passage.low.x;
        const vec3i feet{
            x < 0 ? x + side : x, passage.low.y, std::midpoint(passage.low.z, passage.high.z)
        };
        const auto view = x < 0 ? left.read() : right.read();
        REQUIRE(view.voxel_at(feet).is_empty());
        REQUIRE_FALSE(view.voxel_at(feet - vec3i{0, 1, 0}).is_empty());
        if (x >= 0) {
            CHECK(again.read().voxel_at(feet) == view.voxel_at(feet));
        }
    }
    object.bounds.high.x++;
    CHECK_FALSE(unpack_dungeon(object));
    CHECK_FALSE(dungeon_builder{}.shape_of(object));
}
