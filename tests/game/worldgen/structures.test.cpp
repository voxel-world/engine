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
    template <typename Terrain>
    dungeon_walk(
        Terrain& world, content::plan_box box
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

struct stone_column {
    std::shared_ptr<const ecs::object_shape> shape;
    content::plan_box bounds;

    auto column(
        vec2i at
    ) const -> ecs::terrain_column_draft {
        ecs::terrain_column_draft column{.coord = at};
        constexpr int32 side = content::stored_chunk_side;
        for (int32 y = content::tile_floor_div(bounds.low.y, side);
             y <= content::tile_floor_div(bounds.high.y, side);
             ++y) {
            auto* chunk = column.chunk_at(y, ecs::default_world_units_per_voxel);
            REQUIRE(chunk);
            if (y < 0) {
                chunk->voxels.fill(voxel{color_ids::gray[7]}).value();
            }
            shape->fill(*chunk);
        }
        return column;
    }
};

auto check_floor(
    const dungeon_layout& layout, int32 floor
) -> void {
    CAPTURE(floor);
    const auto y = layout.floor_y(floor);
    std::vector<vec3i> centres;
    std::optional<vec3i> treasury;
    bool hall = false;
    for (const auto& room : layout.rooms) {
        if (room.floor != floor) {
            continue;
        }
        CHECK(room.bounds.low.y == y);
        CHECK(room.centre().y == y);
        centres.push_back(room.centre());
        if (room.kind == room_kind::treasury) {
            treasury = room.centre();
        }
        if (room.kind == room_kind::hall) {
            CHECK(room.bounds.high.y - y + 1 == dungeon_layout::hall_height);
            hall = true;
        }
    }
    REQUIRE(hall);
    REQUIRE(treasury);
    const auto count = static_cast<int32>(centres.size());
    CHECK(count >= (layout.floors == 2 ? 8 : layout.floors <= 4 ? 10 : 12));
    CHECK(count <= (layout.floors == 2 ? 10 : layout.floors <= 4 ? 13 : 16));
    int32 edges    = 0;
    int32 branches = 0;
    for (const auto& path : layout.passages) {
        if (path.low.y != y) {
            continue;
        }
        const auto connected =
            std::ranges::count_if(centres, [&](vec3i at) { return path.meets(at, at); });
        if (connected == 2) {
            ++edges;
            if (path.meets(*treasury, *treasury)) {
                ++branches;
            }
        }
    }
    CHECK(edges >= count);
    CHECK(branches == 1);
}

auto check_walk(
    const dungeon_layout& layout, dungeon_walk& walk
) -> void {
    const vec3i outside = layout.entrance - vec3i{0, 0, 3};
    walk.visit(outside);
    REQUIRE(layout.route.front() == layout.entrance);
    REQUIRE(layout.route.back() == layout.heart);
    for (const auto point : layout.route) {
        CAPTURE(point.x, point.y, point.z);
        CHECK(walk.visited(point));
    }
    for (const auto& room : layout.rooms) {
        const vec3i centre = room.centre();
        CAPTURE(room.floor, centre.x, centre.y, centre.z);
        CHECK(walk.visited(centre));
    }
    for (const auto& run : layout.stairs) {
        CAPTURE(run.floor);
        CHECK(run.bottom.y >= layout.floor_y(run.floor));
        CHECK(run.top.y - run.bottom.y == static_cast<int32>(run.step_count));
        REQUIRE(run.first_passage + run.step_count <= layout.passages.size());
        for (std::size_t step = 0; step < run.step_count; ++step) {
            const auto index = run.first_passage + step;
            const auto& box  = layout.passages[index];
            CHECK(layout.is_step(index));
            CHECK(box.low.y == run.top.y - 1 - static_cast<int32>(step));
            CHECK(walk.visited(
                {std::midpoint(box.low.x, box.high.x),
                 box.low.y,
                 std::midpoint(box.low.z, box.high.z)}
            ));
        }
    }
    walk.visit(layout.heart);
    CHECK(walk.visited(outside));
}

}  // namespace

TEST_CASE(
    "prototype structures fit open dungeons in every region and avoid cave volumes",
    "[world][structures]"
) {
    const auto params = prototype_terrain();
    const auto relief = std::make_shared<const relief_noise>(
        params, game::world_settings{.seed = 42, .region_radius = 2, .prototype = true}
    );
    const auto levels   = overworld_levels(relief);
    const auto& regions = relief->get_regions();
    const auto* home    = regions.info(region_registry::id_of({0, 0}));
    REQUIRE(home);
    std::map<std::string, std::size_t, std::less<>> totals;
    for (const auto& region : regions.regions()) {
        const auto id = region.id;
        CAPTURE(id, region.address.ring, region.address.sector, region.area);
        const auto plan  = levels.planner->plan(id);
        const auto saved = content::encode_region_plan(plan);
        REQUIRE(content::decode_region_plan(saved).value() == plan);
        REQUIRE(content::encode_region_plan(levels.planner->plan(id)) == saved);
        int32 dungeons = 0;
        for (const auto& object : plan.objects) {
            ++totals[object.kind];
            if (object.kind == cave_object) {
                continue;
            }
            if (object.kind == finale_object) {
                CHECK(region.address.ring == 1);
                CHECK(std::ranges::contains(home->neighbours, id));
            }
            if (object.kind == dungeon_object) {
                const auto layout = unpack_dungeon(object);
                REQUIRE(layout);
                const int32 rank = static_cast<int32>(std::lround(region.difficulty)) + dungeons++;
                if (rank < 2) {
                    CHECK(layout->floors == (rank == 0 ? 2 : 4));
                } else {
                    CHECK(layout->floors >= 5);
                    CHECK(layout->floors <= 6);
                }
                REQUIRE(layout->stairs.size() >= static_cast<std::size_t>(layout->floors));
                CHECK(
                    std::ranges::count(layout->rooms, room_kind::heart, &dungeon_room::kind) == 1
                );
                for (int32 floor = 0; floor < layout->floors; ++floor) {
                    check_floor(*layout, floor);
                }
                const vec2i door{layout->entrance.x, layout->entrance.z};
                const auto patch = std::ranges::find_if(plan.ground, [&](const auto& p) {
                    return p.level && p.distance_to(door.x, door.y) == 0;
                });
                REQUIRE(patch != plan.ground.end());
                CHECK(*patch->level == layout->entrance.y - 1);
                CHECK(patch->high.x - patch->low.x < 20);
                CHECK(patch->high.y - patch->low.y < 20);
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
        const float64 side =
            static_cast<float64>(params.region_spacing_voxels) / content::region_cell_voxels;
        const auto fraction = region.area / (side * side);
        if (fraction < 1.5) {
            CHECK(dungeons >= 1);
            CHECK(dungeons <= 3);
        } else if (fraction < 2.5) {
            CHECK(dungeons >= 2);
            CHECK(dungeons <= 5);
        } else {
            CHECK(dungeons >= 3);
            CHECK(dungeons <= 7);
        }
    }
    CHECK(totals[std::string{altar_object}] == 1);
    CHECK(totals[std::string{shrine_object}] == 1);
    CHECK(totals[std::string{finale_object}] == 1);
}

TEST_CASE(
    "prototype merged structure plans survive radius expansion byte for byte", "[world][structures]"
) {
    auto params                    = prototype_terrain();
    params.region_merge_chance     = 1.0F;
    params.region_cross_ring_merge = 1.0F;
    params.dungeons_min            = 2;
    const auto make                = [&](int32 radius) {
        return std::make_shared<const relief_noise>(
            params, world_settings{.seed = 42, .region_radius = radius, .prototype = true}
        );
    };
    const auto home    = make(0);
    const auto inner   = make(1);
    const auto outer   = make(3);
    const auto first   = overworld_levels(home);
    const auto second  = overworld_levels(inner);
    const auto third   = overworld_levels(outer);
    const auto home_id = region_registry::id_of({0, 0});
    CHECK(first.planner->plan(home_id) == second.planner->plan(home_id));
    int32 finales = 0;
    for (const auto& region : inner->get_regions().regions()) {
        CAPTURE(region.id);
        const auto before = second.planner->plan(region.id);
        const auto after  = third.planner->plan(region.id);
        CHECK(content::encode_region_plan(before) == content::encode_region_plan(after));
        finales += static_cast<int32>(
            std::ranges::count(before.objects, finale_object, &content::placed_object::kind)
        );
    }
    CHECK(finales == 1);
    const region_info* largest = nullptr;
    for (const auto& region : outer->get_regions().regions()) {
        if (!inner->get_regions().info(region.id)) {
            content::region_plan hidden{.region = region.id};
            CHECK(structure_planner{*inner}.plan(hidden) == 0);
            CHECK(hidden.objects.empty());
            CHECK(hidden.ground.empty());
        }
        if (region.members.size() <= 1) {
            continue;
        }
        if (!largest || region.area > largest->area) {
            largest = &region;
        }
        for (const auto id : region.members) {
            if (id != region.id) {
                content::region_plan absorbed{.region = id};
                CHECK(structure_planner{*outer}.plan(absorbed) == 0);
                CHECK(absorbed.objects.empty());
                CHECK(absorbed.ground.empty());
            }
        }
    }
    REQUIRE(largest);
    const auto nominal = params.region_spacing_voxels / content::region_cell_voxels;
    REQUIRE(largest->area >= 2.5 * nominal * nominal);
    const auto plan = third.planner->plan(largest->id);
    const auto count =
        std::ranges::count(plan.objects, dungeon_object, &content::placed_object::kind);
    CHECK(count >= 4);
    CHECK(count <= 7);

    params.dungeons_max = params.dungeons_min;
    const auto fixed    = overworld_levels(make(3)).planner->plan(largest->id);
    CHECK(std::ranges::count(fixed.objects, dungeon_object, &content::placed_object::kind) == 2);
}

TEST_CASE(
    "prototype dungeon stairs connect every room and floor on assembled voxels in both directions",
    "[world][structures]"
) {
    for (const int32 depth : {2, 4, 6}) {
        CAPTURE(depth);
        auto params           = prototype_terrain();
        params.dungeon_floors = depth;
        params.dungeons_max   = 1;
        if (depth == 6) {
            params.dungeon_rooms = 16;
        }
        testing::planned_terrain world{params, prototype};
        const auto region   = world.region(region_registry::id_of({0, 0}));
        const auto& objects = region->plan->objects;
        const auto entry =
            std::ranges::find(objects, dungeon_object, &content::placed_object::kind);
        REQUIRE(entry != objects.end());
        const auto layout = unpack_dungeon(*entry);
        REQUIRE(layout);
        REQUIRE(layout->floors == depth);
        if (depth == 6) {
            CHECK(layout->rooms.size() == 96);
        }
        for (const auto& room : layout->rooms) {
            if (room.floor != 0) {
                continue;
            }
            const auto box = room.bounds;
            for (int32 z = box.low.z; z <= box.high.z; ++z) {
                for (int32 x = box.low.x; x <= box.high.x; ++x) {
                    REQUIRE(world.relief().shape_at(x, z).surface >= box.high.y + 3);
                }
            }
        }
        dungeon_walk walk{world, entry->bounds};
        check_walk(*layout, walk);
    }
}

TEST_CASE(
    "prototype dungeon overrides and surface densities control the generated sites",
    "[world][structures]"
) {
    auto params              = prototype_terrain();
    params.dungeons_min      = 3;
    params.dungeon_floors    = 3;
    params.dungeon_rooms     = 8;
    params.graveyard_density = 0;
    params.ruins_density     = 0;
    params.caves             = false;
    const auto levels        = overworld_levels(params, prototype);
    const auto plan          = levels.planner->plan(region_registry::id_of({0, 0}));
    CHECK(std::ranges::count(plan.objects, dungeon_object, &content::placed_object::kind) == 3);
    for (const auto& object : plan.objects) {
        CHECK(object.kind != graveyard_object);
        CHECK(object.kind != ruins_object);
        if (object.kind == dungeon_object) {
            const auto layout = unpack_dungeon(object);
            REQUIRE(layout);
            CHECK(layout->floors == 3);
            CHECK(layout->rooms.size() == 24);
        }
    }
}

TEST_CASE(
    "prototype dungeon minimum survives stretched regions and clipped world corners",
    "[world][structures]"
) {
    bool walked_approach = false;
    for (const float32 spacing : {256.0F, 411.5F}) {
        CAPTURE(spacing);
        auto params                  = prototype_terrain();
        params.region_spacing_voxels = spacing;
        params.region_stretch        = 1.0F;
        params.region_jitter         = 0.45F;
        params.region_warp_frequency = 0.02F;
        params.region_warp_voxels    = 200.0F;
        params.height_scale          = 2.0F;
        params.relief_warp_frequency = 0.02F;
        params.relief_warp_voxels    = 120.0F;
        params.landscape_frequency   = 0.01F;
        params.biome_blend           = 0.01F;
        params.dungeons_min          = 3;
        params.caves                 = false;
        testing::planned_terrain world{
            params, {.seed = 0, .region_radius = std::nullopt, .prototype = true}
        };
        const auto& levels    = world.levels();
        constexpr int32 cell  = content::region_cell_voxels;
        constexpr int32 first = content::world_tile_min * content::tile_side_voxels;
        constexpr int32 last  = (content::world_tile_max + 1) * content::tile_side_voxels - 1;
        const auto& regions   = world.relief().get_regions();
        std::set<content::region_id> targets{region_registry::id_of({0, 0})};
        for (const int32 x : {first, last}) {
            for (const int32 z : {first, last}) {
                const auto id = regions.region_at(x, z);
                REQUIRE(id != content::void_region);
                targets.insert(id);
            }
        }
        for (const auto& region : regions.regions()) {
            if (targets.size() >= 7) {
                break;
            }
            if (region.address.ring == 1) {
                targets.insert(region.id);
            }
        }
        REQUIRE(targets.size() >= 7);
        for (const auto id : targets) {
            CAPTURE(id);
            const auto* owner = regions.info(id);
            REQUIRE(owner);
            const auto plan = levels.planner->plan(id);
            REQUIRE(
                std::ranges::count(plan.objects, dungeon_object, &content::placed_object::kind) == 3
            );
            std::set<content::region_id> occupied;
            for (const auto& object : plan.objects) {
                if (object.kind != dungeon_object) {
                    continue;
                }
                const auto layout = unpack_dungeon(object);
                REQUIRE(layout);
                const auto& box = object.bounds;
                occupied.insert(regions.primary_at(
                    std::midpoint(box.low.x, box.high.x), std::midpoint(box.low.z, box.high.z)
                ));
                if (!walked_approach && layout->compact) {
                    const auto door = layout->entrance;
                    const auto path = std::ranges::find_if(plan.ground, [&](const auto& patch) {
                        return patch.blend == 1 && patch.distance_to(door.x, door.z - 3) == 0;
                    });
                    if (path != plan.ground.end()) {
                        const vec3i outside{
                            path->low.x == door.x ? path->high.x : path->low.x, door.y, door.z - 3
                        };
                        REQUIRE(
                            world.relief().surface_height_at(outside.x, outside.z) == outside.y - 1
                        );
                        dungeon_walk walk{world, box};
                        check_walk(*layout, walk);
                        CHECK(walk.visited(outside));
                        walked_approach = true;
                    }
                }
                for (int32 z = content::tile_floor_div(box.low.z, cell);
                     z <= content::tile_floor_div(box.high.z, cell);
                     ++z) {
                    for (int32 x = content::tile_floor_div(box.low.x, cell);
                         x <= content::tile_floor_div(box.high.x, cell);
                         ++x) {
                        REQUIRE(levels.layout->region_at({x, z}) == id);
                    }
                }
                for (const auto& other : plan.objects) {
                    if (&other != &object) {
                        CHECK_FALSE(other.bounds.meets(box.low, box.high));
                    }
                }
            }
            CHECK(occupied.size() == owner->members.size());
            for (const auto member : owner->members) {
                CHECK(occupied.contains(member));
            }
        }
    }
    REQUIRE(walked_approach);
}

TEST_CASE(
    "prototype folded entrance stairs and compact rooms stay walkable in both orientations",
    "[world][structures]"
) {
    for (const uint64 seed : {42U, 43U}) {
        CAPTURE(seed);
        const dungeon_spec spec{
            .floors  = 6,
            .rooms   = 16,
            .descent = dungeon_layout::floor_drop + 2 * dungeon_spec::lap_drop,
            .compact = true
        };
        const auto object = pack_dungeon({}, seed, spec);
        const auto layout = unpack_dungeon(object);
        REQUIRE(layout);
        CHECK(layout->floor_y(0) == -spec.descent);
        CHECK(layout->stairs.size() == 14);
        const stone_column stone{dungeon_builder{}.shape_of(object), object.bounds};
        REQUIRE(stone.shape);
        dungeon_walk walk{stone, object.bounds};
        check_walk(*layout, walk);
    }
}

TEST_CASE(
    "prototype compact dungeons respect bounds and optional loops", "[world][structures]"
) {
    for (const uint64 seed : {42U, 43U}) {
        dungeon_spec spec{.floors = 6, .rooms = 16, .descent = 22, .branching = 0, .compact = true};
        auto object       = pack_dungeon({0, 42, 0}, seed, spec);
        const auto sparse = unpack_dungeon(object);
        REQUIRE(sparse);
        CHECK(sparse->compact);
        CHECK(sparse->rooms.size() == 96);
        const auto within = [&](content::plan_box box) {
            REQUIRE(box.meets(box.low, box.low));
            REQUIRE(object.bounds.meets(box.low - vec3i{1}, box.low - vec3i{1}));
            REQUIRE(object.bounds.meets(box.high + vec3i{1}, box.high + vec3i{1}));
        };
        for (const auto& room : sparse->rooms) {
            within(room.bounds);
        }
        for (const auto& passage : sparse->passages) {
            within(passage);
        }
        spec.branching   = 100;
        const auto dense = unpack_dungeon(pack_dungeon({0, 42, 0}, seed, spec));
        REQUIRE(dense);
        CHECK(dense->passages.size() > sparse->passages.size());
        object.numbers.pop_back();
        CHECK_FALSE(unpack_dungeon(object));
        spec.descent = spec.max_descent() + 1;
        CHECK_FALSE(unpack_dungeon(pack_dungeon({0, 42, 0}, seed, spec)));
    }
}

TEST_CASE(
    "prototype dungeon geometry is independent of chunk order on tile seams", "[world][structures]"
) {
    content::placed_object object{
        .kind = std::string{dungeon_object}, .seed = 0xFFFFU, .bounds = dungeon_bounds({0, 32, 0})
    };
    const auto layout = unpack_dungeon(object);
    REQUIRE(layout);
    REQUIRE(layout->stairs.size() == 2);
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
    int32 steps      = 0;
    for (const auto& passage : layout->passages) {
        if (passage.low.z <= 0 || passage.low.y < 1 || passage.low.x != passage.high.x) {
            continue;
        }
        ++steps;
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
    CHECK(steps == dungeon_layout::floor_drop);
    object.bounds.high.x++;
    CHECK_FALSE(unpack_dungeon(object));
    CHECK_FALSE(dungeon_builder{}.shape_of(object));
}
