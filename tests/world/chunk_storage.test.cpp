#include <catch2/catch_test_macros.hpp>

import std;

import vw.core;
import vw.world.content;
import vw.world;

using namespace vw;
using namespace vw::ecs;

namespace {

auto empty_volume(
    world& w
) -> std::shared_ptr<vw::content::chunk_volume> {
    auto draft = vw::content::model_draft::create({64, 64, 64}).value();
    return std::make_shared<vw::content::chunk_volume>(
        w.system<model_system>().publish_static(std::move(draft)).value()
    );
}

auto make_chunk(
    world& w, vec3i coord
) -> std::unique_ptr<chunk> {
    return std::make_unique<chunk>(w, coord, empty_volume(w));
}

}  // namespace

TEST_CASE(
    "chunk storage keeps chunk addresses while compacting dense entries", "[world][chunk_storage]"
) {
    world w;
    chunk_storage held;
    constexpr uint32 count = 48;
    std::array<chunk*, count> pointers{};
    for (uint32 index = 0; index < count; ++index) {
        const vec3i coord{static_cast<int32>(index), -3, -7};
        auto value                   = make_chunk(w, coord);
        pointers[index]              = value.get();
        const auto [found, inserted] = held.insert(coord, std::move(value));
        REQUIRE(inserted);
        CHECK(found == pointers[index]);
    }
    CHECK(held.size() == count);
    const chunk_storage& read = held;
    for (uint32 index = 0; index < count; ++index) {
        CHECK(read.find({static_cast<int32>(index), -3, -7}) == pointers[index]);
    }
    auto duplicate      = make_chunk(w, {7, -3, -7});
    const auto repeated = held.insert({7, -3, -7}, std::move(duplicate));
    CHECK_FALSE(repeated.second);
    CHECK(repeated.first == pointers[7]);
    CHECK(held.size() == count);
    CHECK_FALSE(held.insert({100, 0, 0}, nullptr).second);
    CHECK(held.find({100, 0, 0}) == nullptr);

    REQUIRE(held.erase({7, -3, -7}));
    REQUIRE(held.erase({0, -3, -7}));
    REQUIRE(held.erase({static_cast<int32>(count - 1), -3, -7}));
    CHECK_FALSE(held.erase({7, -3, -7}));
    CHECK(held.size() == count - 3);
    std::array<uint32, count> visits{};
    held.for_each([&](const vec3i& coord, const chunk& value) {
        REQUIRE(coord.x >= 0);
        REQUIRE(coord.x < static_cast<int32>(count));
        const auto index = static_cast<uint32>(coord.x);
        CHECK(std::addressof(value) == pointers[index]);
        CHECK(read.find(coord) == pointers[index]);
        ++visits[index];
    });
    for (uint32 index = 0; index < count; ++index) {
        const bool erased = index == 0 || index == 7 || index == count - 1;
        CHECK(visits[index] == (erased ? 0U : 1U));
        CHECK((read.find({static_cast<int32>(index), -3, -7}) == nullptr) == erased);
    }
}

TEST_CASE(
    "chunk storage integration preserves empty known columns and dense traversal",
    "[world][grid][chunk_storage]"
) {
    world w;
    world_grid grid{w};
    const world_read_context context{grid};
    constexpr vec3i empty{-4, 17, 8};
    CHECK(context.read(empty).kind == world_chunk_kind::unknown);
    grid.register_column({empty.x, empty.z}, {});
    CHECK(context.read(empty).kind == world_chunk_kind::air);
    CHECK(grid.chunk_count() == 0);

    constexpr vec3i placed{3, -2, -5};
    const auto* original = grid.place_chunk(placed, empty_volume(w));
    REQUIRE(original != nullptr);
    grid.register_column({placed.x, placed.z}, {placed.y});
    CHECK(context.read(placed).kind == world_chunk_kind::data);
    uint32 visited = 0;
    grid.for_each_chunk([&](const vec3i& coord, const chunk& value) {
        CHECK(coord == placed);
        CHECK(std::addressof(value) == original);
        ++visited;
    });
    CHECK(visited == 1);
    grid.unload_column({placed.x, placed.z});
    CHECK(context.read(placed).kind == world_chunk_kind::unknown);
    CHECK(context.read(empty).kind == world_chunk_kind::air);
    CHECK(grid.chunk_count() == 0);
    grid.unload_column({empty.x, empty.z});
    CHECK(context.read(empty).kind == world_chunk_kind::unknown);
}
