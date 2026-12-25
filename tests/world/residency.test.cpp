#include <catch2/catch_test_macros.hpp>

import std;

import vw.core;
import vw.world;
import vw.world.content;

using namespace vw;
using namespace vw::ecs;

namespace {

auto planner_at(
    std::initializer_list<vec3i> chunks, int32 radius, int32 half_height = 3
) -> residency_planner {
    std::vector<residency_viewer> viewers;
    for (const vec3i chunk : chunks) {
        viewers.push_back({
            .chunk  = chunk,
            .shells = {
                .near    = {.radius = 2, .half_height = 2},
                .visible = {.radius = radius, .half_height = half_height},
            },
        });
    }
    residency_planner planner;
    static_cast<void>(planner.set_viewers(viewers));
    return planner;
}

auto columns_of(
    column_streamer& streamer
) -> std::vector<vec2i> {
    std::vector<vec2i> columns;
    while (!streamer.is_done()) {
        streamer.begin_frame();
        while (const auto column = streamer.next()) {
            columns.push_back(*column);
        }
    }
    return columns;
}

}  // namespace

TEST_CASE(
    "the visible shell is round and as wide along both axes", "[world][residency]"
) {
    const auto planner = planner_at({{0, 0, 0}}, 16);
    CHECK(planner.is_visible({16, 0, 0}));
    CHECK(planner.is_visible({0, 3, -16}));
    CHECK_FALSE(planner.is_visible({17, 0, 0}));
    CHECK_FALSE(planner.is_visible({16, 0, 16}));
    CHECK_FALSE(planner.is_visible({0, 4, 0}));

    int32 columns = 0;
    planner.for_each_visible_column([&](vec2i) { ++columns; });
    CHECK(columns < 33 * 33 * 9 / 10);
}

TEST_CASE(
    "every neighbour of a visible chunk is wanted and every wanted chunk is kept",
    "[world][residency]"
) {
    for (const int32 radius : {1, 2, 6, 8, 12, 16, 24}) {
        const auto planner = planner_at({{3, 0, -5}}, radius);
        int32 wrong        = 0;
        planner.for_each_visible([&](vec3i chunk) {
            for (int32 step = 0; step < 27; ++step) {
                const vec3i near =
                    chunk + vec3i{(step % 3) - 1, ((step / 3) % 3) - 1, (step / 9) - 1};
                wrong += planner.is_wanted(near) && planner.is_kept(near) ? 0 : 1;
            }
        });
        CHECK(wrong == 0);
    }
}

TEST_CASE(
    "every tile under a kept column is planned and kept", "[world][residency]"
) {
    for (const int32 radius : {6, 16, 24}) {
        const auto planner = planner_at({{7, 0, 0}}, radius);
        std::unordered_set<content::tile_coord> planned;
        for (const auto& entry : planner.tile_plan()) {
            planned.insert(entry.tile);
            CHECK(planner.keeps_tile(entry.tile));
        }
        for (int32 z = -30; z <= 30; ++z) {
            for (int32 x = -30; x <= 40; ++x) {
                if (planner.keeps_column({x, z})) {
                    CHECK(planned.contains(content::tile_of_column({x, z})));
                }
            }
        }
    }
}

TEST_CASE(
    "the streamer gives every wanted column once, nearest first", "[world][residency]"
) {
    const auto planner = planner_at({{0, 0, 0}, {10, 0, 0}}, 8);
    column_streamer streamer;
    streamer.plan(planner);

    std::set<std::pair<int32, int32>> wanted;
    planner.for_each_wanted_column([&](vec2i column) { wanted.emplace(column.x, column.y); });

    const auto given = columns_of(streamer);
    CHECK(given.size() == wanted.size());
    CHECK(std::ranges::is_sorted(given, {}, [&](vec2i column) {
        return planner.distance_sq(column);
    }));
    for (const vec2i column : given) {
        CHECK(wanted.erase({column.x, column.y}) == 1);
    }

    streamer.rewind();
    CHECK(columns_of(streamer) == given);
}

TEST_CASE(
    "the streamer looks at a bounded number of columns in a frame", "[world][residency]"
) {
    column_streamer streamer;
    streamer.plan(planner_at({{0, 0, 0}}, 24));
    const uint32 total = streamer.left();
    REQUIRE(total > column_streamer::columns_per_frame);

    streamer.begin_frame();
    while (streamer.next()) {}
    CHECK(streamer.left() == total - column_streamer::columns_per_frame);
    CHECK_FALSE(streamer.is_done());
}

TEST_CASE(
    "the guard ring surrounds the near shell inside the visible one", "[world][residency]"
) {
    const auto planner = planner_at({{0, 0, 0}}, 6);
    std::unordered_set<vec3i> guarded;
    planner.for_each_guarded([&](vec3i chunk) { guarded.insert(chunk); });
    planner.for_each_near([&](vec3i chunk) {
        for (const vec3i side : {vec3i{1, 0, 0}, vec3i{0, 1, 0}, vec3i{0, 0, -1}}) {
            CHECK(guarded.contains(chunk + side));
        }
    });

    const auto tight = planner_at({{0, 0, 0}}, 2, 2);
    tight.for_each_guarded([&](vec3i chunk) { CHECK(tight.is_visible(chunk)); });
}
