#include <catch2/catch_test_macros.hpp>

import std;
import vw.core;

using namespace vw;

TEST_CASE("a coord map finds what was put and forgets what was erased", "[coord_map]") {
    coord_map<vec3i, int32> held;
    CHECK(held.find({0, 0, 0}) == nullptr);

    auto [value, made] = held.try_emplace({1, -2, 3});
    REQUIRE(made);
    *value = 7;
    CHECK(*held.find({1, -2, 3}) == 7);
    CHECK_FALSE(held.try_emplace({1, -2, 3}).second);
    CHECK(held.size() == 1);

    CHECK(held.erase({1, -2, 3}));
    CHECK_FALSE(held.erase({1, -2, 3}));
    CHECK(held.find({1, -2, 3}) == nullptr);
    CHECK(held.size() == 0);
}

TEST_CASE("a coord map agrees with an ordered map through growth and erasure", "[coord_map]") {
    std::mt19937 dice{5U};
    std::uniform_int_distribution<int32> near{-12, 12};
    std::uniform_int_distribution<int32> act{0, 2};
    coord_map<vec3i, int32> held;
    std::map<std::tuple<int32, int32, int32>, int32> truth;

    for (int32 step = 0; step < 20000; ++step) {
        const vec3i at{near(dice), near(dice) / 4, near(dice)};
        const auto key = std::tuple{at.x, at.y, at.z};
        if (act(dice) == 0) {
            CHECK(held.erase(at) == (truth.erase(key) == 1));
        } else {
            auto [value, made] = held.try_emplace(at);
            CHECK(made == !truth.contains(key));
            *value     = step;
            truth[key] = step;
        }
    }

    CHECK(held.size() == truth.size());
    for (const auto& [key, value] : truth) {
        const int32* found = held.find({std::get<0>(key), std::get<1>(key), std::get<2>(key)});
        REQUIRE(found != nullptr);
        CHECK(*found == value);
    }
    uint32 visited = 0;
    held.for_each([&](const vec3i& at, int32 value) {
        ++visited;
        CHECK(truth.at({at.x, at.y, at.z}) == value);
    });
    CHECK(visited == truth.size());
}

TEST_CASE("a coord map keeps the buffer of a moved value", "[coord_map]") {
    coord_map<vec2i, std::vector<int32>> columns;
    *columns.try_emplace({0, 0}).first = {1, 2, 3};
    const int32* first = columns.find({0, 0})->data();
    for (int32 x = 1; x < 200; ++x) {
        *columns.try_emplace({x, -x}).first = {x};
    }
    CHECK(columns.find({0, 0})->data() == first);
    CHECK(*columns.find({0, 0}) == std::vector<int32>{1, 2, 3});
}
