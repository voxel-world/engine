#include <catch2/catch_test_macros.hpp>

import std;

import vw.core;
import vw.world.content;
import vw.world;
import vw.game.worldgen;
import vw.testing;

using namespace vw;
using namespace vw::ecs;
using namespace vw::game;

namespace {

constexpr int32 side = content::stored_chunk_side;

template <typename Work>
auto in_parallel(
    int32 count, const Work& work
) -> void {
    const auto cores = static_cast<int32>(std::max(1U, std::thread::hardware_concurrency()));
    std::atomic<int32> next{0};
    std::vector<std::jthread> crew;
    for (int32 one = 0; one < std::min(cores, count); ++one) {
        crew.emplace_back([&] {
            for (int32 at = next.fetch_add(1); at < count; at = next.fetch_add(1)) {
                work(at);
            }
        });
    }
}

auto open_land(
    uint32 seed
) -> terrain_params {
    terrain_params params{};
    params.seed   = seed;
    params.island = false;
    return params;
}

auto networks_of(
    const content::region_plan& plan
) -> std::vector<cave_network> {
    std::vector<cave_network> found;
    for (const auto& object : plan.objects) {
        auto network = unpack_network(object);
        REQUIRE(network);
        found.push_back(std::move(*network));
    }
    return found;
}

class dug_ground {
public:
    dug_ground(
        testing::planned_terrain& terrain, content::plan_box box
    )
        : low_{chunk_of_(box.low)}, count_{chunk_of_(box.high) - low_ + vec3i{1}} {
        solid_.assign(static_cast<std::size_t>(count_.x * count_.y * count_.z), {});
        in_parallel(count_.x * count_.z, [&](int32 at) {
            const vec2i place{at % count_.x, at / count_.x};
            auto column = terrain.column(vec2i{low_.x, low_.z} + place);
            for (const auto& level : column.solid) {
                if (auto* held = chunk_at_({place.x, level.y - low_.y, place.y})) {
                    held->assign(static_cast<std::size_t>(side * side * side), 1);
                }
            }
            for (const auto& chunk : column.chunks) {
                auto* held = chunk_at_({place.x, chunk.coord.y - low_.y, place.y});
                if (held == nullptr) {
                    continue;
                }
                held->assign(static_cast<std::size_t>(side * side * side), 0);
                const auto view = chunk.voxels.read();
                for (int32 y = 0; y < side; ++y) {
                    for (int32 z = 0; z < side; ++z) {
                        for (int32 x = 0; x < side; ++x) {
                            const voxel here = view.voxel_at({x, y, z});
                            (*held)[local_index_({x, y, z})] =
                                here.is_empty() || here.material == material_ids::leaves ? 0 : 1;
                        }
                    }
                }
            }
        });
    }

    [[nodiscard]] auto is_solid(
        vec3i at
    ) const -> bool {
        const vec3i chunk = chunk_of_(at) - low_;
        const auto* held  = const_cast<dug_ground*>(this)->chunk_at_(chunk);
        return held != nullptr && !held->empty() &&
            (*held)[local_index_(at - ((chunk + low_) * side))] != 0;
    }

    [[nodiscard]] auto stands(
        vec3i at, cave_section body
    ) const -> bool {
        bool held_up = false;
        for (int32 z = 0; z < body.width; ++z) {
            for (int32 x = 0; x < body.width; ++x) {
                for (int32 y = 0; y < body.height; ++y) {
                    if (is_solid(at + vec3i{x, y, z})) {
                        return false;
                    }
                }
                held_up = held_up || is_solid(at + vec3i{x, -1, z});
            }
        }
        return held_up;
    }

private:
    [[nodiscard]] static auto chunk_of_(
        vec3i at
    ) -> vec3i {
        return {
            content::tile_floor_div(at.x, side),
            content::tile_floor_div(at.y, side),
            content::tile_floor_div(at.z, side)
        };
    }

    [[nodiscard]] static auto local_index_(
        vec3i at
    ) -> std::size_t {
        return static_cast<std::size_t>((((at.y * side) + at.z) * side) + at.x);
    }

    [[nodiscard]] auto chunk_at_(
        vec3i at
    ) -> std::vector<uint8>* {
        if (at.x < 0 || at.y < 0 || at.z < 0 || at.x >= count_.x || at.y >= count_.y ||
            at.z >= count_.z) {
            return nullptr;
        }
        return &solid_[static_cast<std::size_t>((((at.y * count_.z) + at.z) * count_.x) + at.x)];
    }

    vec3i low_{};
    vec3i count_{};
    std::vector<std::vector<uint8>> solid_;
};

auto footing_near(
    const dug_ground& ground, vec3i about, int32 reach
) -> std::optional<vec3i> {
    const vec3i centre =
        about - vec3i{cave_network::passable.width / 2, 0, cave_network::passable.width / 2};
    for (int32 ring = 0; ring <= reach; ++ring) {
        for (int32 y = 4; y >= -4; --y) {
            for (int32 z = -ring; z <= ring; ++z) {
                for (int32 x = -ring; x <= ring; ++x) {
                    const vec3i at = centre + vec3i{x, y, z};
                    if (std::max(std::abs(x), std::abs(z)) == ring &&
                        ground.stands(at, cave_network::passable)) {
                        return at;
                    }
                }
            }
        }
    }
    return std::nullopt;
}

auto walk_from(
    const dug_ground& ground, vec3i start, content::plan_box within
) -> std::unordered_set<vec3i> {
    std::unordered_set<vec3i> seen{start};
    std::deque<vec3i> queue{start};
    while (!queue.empty()) {
        const vec3i at = queue.front();
        queue.pop_front();
        for (const vec3i way : {vec3i{1, 0, 0}, vec3i{-1, 0, 0}, vec3i{0, 0, 1}, vec3i{0, 0, -1}}) {
            for (int32 rise = 1; rise >= -2; --rise) {
                const vec3i next = at + way + vec3i{0, rise, 0};
                if (within.meets(next, next) && !seen.contains(next) &&
                    ground.stands(next, cave_network::passable)) {
                    seen.insert(next);
                    queue.push_back(next);
                }
            }
        }
    }
    return seen;
}

auto unreached_rooms(
    testing::planned_terrain& terrain, const cave_network& network
) -> std::string {
    auto box = network.bounds();
    box.low  = box.low - vec3i{16, 8, 16};
    box.high = box.high + vec3i{16, 16, 16};
    const dug_ground ground{terrain, box};

    std::string trouble;
    for (const auto& passage : network.passages) {
        if (passage.from != cave_passage::open_sky) {
            continue;
        }
        const vec3i mouth = passage.path.front();
        const auto start  = footing_near(ground, mouth, 3);
        if (!start) {
            trouble += std::format("no footing at mouth {} {} {}; ", mouth.x, mouth.y, mouth.z);
            continue;
        }
        const auto reached = walk_from(ground, *start, box);
        for (std::size_t at = 0; at < network.rooms.size(); ++at) {
            const vec3i floor = network.rooms[at].floor;
            const auto goal   = footing_near(ground, floor, 3);
            if (!goal || !reached.contains(*goal)) {
                trouble += std::format(
                    "room {} at {} {} {} is cut off from mouth {} {} {}; ",
                    at,
                    floor.x,
                    floor.y,
                    floor.z,
                    mouth.x,
                    mouth.y,
                    mouth.z
                );
            }
        }
    }
    return trouble;
}

}  // namespace

TEST_CASE(
    "every room of every cave can be walked to from the sky", "[world][caves]"
) {
    std::size_t checked = 0;
    for (const uint32 seed : {42U, 7U, 1234U}) {
        testing::planned_terrain terrain{open_land(seed)};
        for (const vec2i cell : {vec2i{0, 0}, vec2i{2, -1}}) {
            const auto region = terrain.region(region_registry::id_of(cell));
            for (const auto& network : networks_of(*region->plan)) {
                REQUIRE(network.linked_to_sky());
                const auto trouble = unreached_rooms(terrain, network);
                INFO("seed " << seed << ", region " << cell.x << " " << cell.y << ": " << trouble);
                CHECK(trouble.empty());
                ++checked;
            }
        }
    }
    REQUIRE(checked >= 24);
}

TEST_CASE(
    "a home island has caves too and they keep away from its edge", "[world][caves]"
) {
    testing::planned_terrain terrain{terrain_params{}};
    const auto region   = terrain.region(region_registry::id_of({0, 0}));
    const auto networks = networks_of(*region->plan);
    REQUIRE_FALSE(networks.empty());
    for (const auto& network : networks) {
        CHECK(unreached_rooms(terrain, network).empty());
        for (const auto& room : network.rooms) {
            const auto shape = terrain.relief().shape_at(room.floor.x, room.floor.z);
            CHECK_FALSE(shape.is_void());
            CHECK(room.floor.y > shape.bottom + cave_network::room_dip);
        }
    }
}

TEST_CASE(
    "a cave stays inside its region, under a roof and above the dungeon floor", "[world][caves]"
) {
    const auto params = open_land(42);
    testing::planned_terrain terrain{params};
    const auto id     = region_registry::id_of({1, 1});
    const auto region = terrain.region(id);
    REQUIRE_FALSE(region->plan->objects.empty());
    for (const auto& object : region->plan->objects) {
        CHECK(object.bounds.high.x - object.bounds.low.x < content::region_plan::largest_object);
        CHECK(object.bounds.high.z - object.bounds.low.z < content::region_plan::largest_object);
    }
    for (const auto& network : networks_of(*region->plan)) {
        for (const auto& room : network.rooms) {
            const auto surface = terrain.relief().surface_height_at(room.floor.x, room.floor.z);
            REQUIRE(surface);
            CHECK(terrain.relief().get_regions().region_at(room.floor.x, room.floor.z) == id);
            CHECK(room.floor.y + room.height < *surface);
            CHECK(room.floor.y > *surface - ((params.dungeon_depth_chunks + 1) * side));
        }
        for (const auto& passage : network.passages) {
            CHECK(passage.radius >= cave_network::least_radius);
            CHECK(passage.height >= cave_network::least_height);
        }
    }
}

TEST_CASE(
    "a region plan with caves is the same every time and survives packing", "[world][caves]"
) {
    const auto id = region_registry::id_of({-1, 2});
    testing::planned_terrain first{open_land(9)};
    testing::planned_terrain second{open_land(9)};
    const auto plan = first.region(id)->plan;
    REQUIRE(*plan == *second.region(id)->plan);
    REQUIRE_FALSE(plan->objects.empty());

    const auto stored = content::decode_region_plan(content::encode_region_plan(*plan));
    REQUIRE(stored);
    REQUIRE(*stored == *plan);

    auto object        = plan->objects.front();
    const auto network = unpack_network(object);
    REQUIRE(network);
    REQUIRE(pack_network(*network, object.seed) == object);
    object.numbers.pop_back();
    REQUIRE_FALSE(unpack_network(object));
    REQUIRE(cave_builder{}.shape_of(object) == nullptr);
}

TEST_CASE(
    "the rock outside caves and the surface is never a chunk of its own", "[world][caves]"
) {
    testing::planned_terrain terrain{open_land(42)};
    const auto region  = terrain.region(region_registry::id_of({0, 0}));
    std::size_t hidden = 0;
    for (int32 cz = 0; cz < 4; ++cz) {
        for (int32 cx = 0; cx < 4; ++cx) {
            const auto column = terrain.column({cx, cz});
            int32 lowest      = std::numeric_limits<int32>::max();
            for (int32 z = 0; z <= side; z += 8) {
                for (int32 x = 0; x <= side; x += 8) {
                    lowest = std::min(
                        lowest,
                        terrain.relief().surface_height_at((cx * side) + x, (cz * side) + z).value()
                    );
                }
            }
            for (const auto& chunk : column.chunks) {
                const bool dug     = std::ranges::any_of(region->shapes, [&](const auto& shape) {
                    return shape->touches(chunk.coord);
                });
                const bool surface = ((chunk.coord.y + 1) * side) > lowest - 16;
                const bool bottom  = chunk.coord.y == content::world_chunk_min_y;
                CHECK((dug || surface || bottom));
            }
            hidden += column.solid.size();
        }
    }
    REQUIRE(hidden > 16 * 40);
}

TEST_CASE(
    "how long a region plan takes and what it holds", "[.][measure][caves]"
) {
    for (const vec2i cell : {vec2i{0, 0}, vec2i{1, 0}, vec2i{-2, 3}, vec2i{5, 5}}) {
        testing::planned_terrain terrain{open_land(42)};
        const auto started = std::chrono::steady_clock::now();
        const auto region  = terrain.region(region_registry::id_of(cell));
        const float64 ms =
            std::chrono::duration<float64, std::milli>(std::chrono::steady_clock::now() - started)
                .count();
        std::size_t rooms  = 0;
        std::size_t mouths = 0;
        int32 deepest      = 0;
        for (const auto& network : networks_of(*region->plan)) {
            rooms += network.rooms.size();
            mouths += static_cast<std::size_t>(
                std::ranges::count(network.passages, cave_passage::open_sky, &cave_passage::from)
            );
            for (const auto& room : network.rooms) {
                deepest = std::min(deepest, room.floor.y);
            }
        }
        if (cell == vec2i{0, 0}) {
            for (const auto& network : networks_of(*region->plan)) {
                const auto& entry = network.passages.front();
                const auto& room  = std::ranges::max(network.rooms, {}, &cave_room::radius);
                std::println(
                    "  mouth {} {} {} leads to {} {} {}; widest room {} {} {}, radius {}",
                    entry.path[0].x,
                    entry.path[0].y,
                    entry.path[0].z,
                    entry.path[1].x,
                    entry.path[1].y,
                    entry.path[1].z,
                    room.floor.x,
                    room.floor.y,
                    room.floor.z,
                    room.radius
                );
            }
        }
        std::println(
            "region {} {}: {:.1f} ms, {} networks, {} rooms, {} mouths, deepest {}, plan {} bytes",
            cell.x,
            cell.y,
            ms,
            region->plan->objects.size(),
            rooms,
            mouths,
            deepest,
            content::encode_region_plan(*region->plan).size()
        );
    }
}
