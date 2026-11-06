#include <catch2/catch_test_macros.hpp>

import std;
import vw.core;
import vw.ecs;
import vw.world;

using namespace vw;
using namespace vw::ecs;

TEST_CASE(
    "placement flora addresses occupied cells and groups their support", "[placement][cover]"
) {
    placement_index index;
    REQUIRE(index.set_cover({-1, 64, -65}, 255));
    CHECK(index.cover_at({-1, 64, -65}) == 255);
    CHECK(index.cover_at({-1, 63, -65}) == 0);
    CHECK(index.read_cover({-1, 1, -2}).empty());
    const auto view = index.read_cover({-1, 0, -2});
    REQUIRE(view.size() == 1);
    view.for_each([](const cover_entry& entry) {
        CHECK(entry.support == vec3i{63, 63, 63});
        CHECK(entry.form == 255);
    });
    CHECK(index.cover_count() == 1);
    CHECK(index.cover_chunk_count() == 1);
    const int32 minimum = std::numeric_limits<int32>::min();
    CHECK_FALSE(index.set_cover({0, minimum, 0}, 1));
    CHECK(index.cover_at({0, minimum, 0}) == 0);
    REQUIRE(index.set_cover({minimum, minimum + 1, minimum}, 2));
    CHECK(index.cover_at({minimum, minimum + 1, minimum}) == 2);
    const int32 maximum = std::numeric_limits<int32>::max();
    REQUIRE(index.set_cover({maximum, maximum, maximum}, 3));
    CHECK(index.cover_at({maximum, maximum, maximum}) == 3);
}

TEST_CASE(
    "flora revisions survive noops deletion reinsertion and index replacement", "[placement][cover]"
) {
    placement_index index;
    CHECK(index.read_cover({0, 0, 0}).revision() == 0);
    CHECK_FALSE(index.set_cover({3, 4, 5}, 0));
    REQUIRE(index.set_cover({3, 4, 5}, 2));
    const auto first = index.read_cover({0, 0, 0}).revision();
    CHECK(first > 0);
    CHECK_FALSE(index.set_cover({3, 4, 5}, 2));
    CHECK(index.read_cover({0, 0, 0}).revision() == first);
    REQUIRE(index.set_cover({3, 4, 5}, 3));
    CHECK(index.read_cover({0, 0, 0}).revision() > first);
    REQUIRE(index.set_cover({3, 4, 5}, 0));
    CHECK(index.cover_count() == 0);
    CHECK(index.cover_chunk_count() == 0);
    CHECK(index.read_cover({0, 0, 0}).revision() == 0);
    REQUIRE(index.set_cover({3, 4, 5}, 2));
    const auto reinserted = index.read_cover({0, 0, 0}).revision();
    CHECK(reinserted > first);
    placement_index another;
    REQUIRE(another.set_cover({3, 4, 5}, 2));
    CHECK(another.read_cover({0, 0, 0}).revision() > reinserted);
}

TEST_CASE(
    "flora bulk replacement rejects every malformed batch before publishing", "[placement][cover]"
) {
    placement_index index;
    REQUIRE(index.set_cover({2, 3, 4}, 1));
    const auto revision = index.read_cover({0, 0, 0}).revision();
    const std::array<cover_entry, 2> duplicate{{{{5, 6, 7}, 1}, {{5, 6, 7}, 2}}};
    const std::array<cover_entry, 2> outside{{{{5, 6, 7}, 1}, {{64, 1, 1}, 2}}};
    const std::array<cover_entry, 2> negative{{{{5, 6, 7}, 1}, {{1, -1, 1}, 2}}};
    const std::array<cover_entry, 2> empty_form{{{{5, 6, 7}, 1}, {{1, 1, 1}, 0}}};
    for (const auto& batch : {duplicate, outside, negative, empty_form}) {
        const auto result = index.replace_cover({0, 0, 0}, batch);
        REQUIRE_FALSE(result);
        CHECK(result.error() == placement_error::invalid_footprint);
        CHECK(index.cover_at({2, 3, 4}) == 1);
        CHECK(index.cover_at({5, 7, 7}) == 0);
        CHECK(index.cover_count() == 1);
        CHECK(index.read_cover({0, 0, 0}).revision() == revision);
    }
    const std::array<cover_entry, 1> original{{{{2, 2, 4}, 1}}};
    const auto unchanged = index.replace_cover({0, 0, 0}, original);
    REQUIRE(unchanged);
    CHECK_FALSE(*unchanged);
    CHECK(index.read_cover({0, 0, 0}).revision() == revision);
    const auto cleared = index.replace_cover({0, 0, 0}, {});
    REQUIRE(cleared);
    CHECK(*cleared);
    CHECK(index.cover_count() == 0);
    CHECK(index.cover_chunk_count() == 0);
    const auto absent = index.replace_cover({0, 0, 0}, {});
    REQUIRE(absent);
    CHECK_FALSE(*absent);
    const std::array<cover_entry, 1> overflow{{{{1, 63, 1}, 1}}};
    CHECK_FALSE(index.replace_cover({0, std::numeric_limits<int32>::max() >> 6, 0}, overflow));
}

TEST_CASE(
    "dense flora imports preserve sorted support enumeration and counts", "[placement][cover]"
) {
    placement_index index;
    std::vector<cover_entry> entries;
    for (int32 z = 63; z >= 0; --z) {
        for (int32 x = 63; x >= 0; --x) {
            entries.push_back({.support = {x, 63, z}, .form = static_cast<uint8>(1 + (x % 16))});
        }
    }
    const auto loaded = index.replace_cover({-1, 0, -1}, entries);
    REQUIRE(loaded);
    CHECK(*loaded);
    CHECK(index.cover_count() == 4096);
    CHECK(index.read_cover({-1, 0, -1}).size() == 4096);
    int32 cursor = 0;
    index.read_cover({-1, 0, -1}).for_each([&](const cover_entry& entry) {
        CHECK(entry.support == vec3i{cursor % 64, 63, cursor / 64});
        CHECK(index.cover_at({entry.support.x - 64, 64, entry.support.z - 64}) == entry.form);
        ++cursor;
    });
    CHECK(cursor == 4096);
    const auto revision = index.read_cover({-1, 0, -1}).revision();
    const auto same     = index.replace_cover({-1, 0, -1}, entries);
    REQUIRE(same);
    CHECK_FALSE(*same);
    CHECK(index.read_cover({-1, 0, -1}).revision() == revision);
}

TEST_CASE(
    "flora column removal keeps unrelated columns and invalidates point caches",
    "[placement][cover]"
) {
    placement_index index;
    REQUIRE(index.set_cover({-1, 64, -1}, 1));
    REQUIRE(index.set_cover({-1, 128, -1}, 2));
    REQUIRE(index.set_cover({64, 64, -1}, 3));
    for (int32 i = 0; i < 128; ++i) {
        REQUIRE(index.set_cover({i * 64, 1, 128}, 4));
        CHECK(index.cover_at({-1, 64, -1}) == 1);
    }
    CHECK(index.cover_count() == 131);
    index.erase_cover_column({-1, -1});
    CHECK(index.cover_at({-1, 64, -1}) == 0);
    CHECK(index.cover_at({-1, 128, -1}) == 0);
    CHECK(index.cover_at({64, 64, -1}) == 3);
    CHECK(index.cover_count() == 129);
    CHECK(index.cover_chunk_count() == 129);
    index.erase_cover_column({-1, -1});
    CHECK(index.cover_count() == 129);
    REQUIRE(index.set_cover({-1, 64, -1}, 5));
    CHECK(index.cover_at({-1, 64, -1}) == 5);
}

TEST_CASE(
    "flora leaves fixture masks and empty cube skips unchanged", "[placement][cover]"
) {
    placement_index index;
    REQUIRE(index.set_cover({2, 3, 4}, 1));
    CHECK(index.probe({2, 3, 4}).owner == invalid_entity);
    CHECK(index.probe({2, 3, 4}).open_side == 64);
    CHECK(index.chunk_count() == 0);
    CHECK(index.page_count() == 0);
    const vec3i at{9, 3, 4};
    const entity owner{7, 3};
    REQUIRE(index.reserve({.low = at, .high = at}, owner));
    CHECK(index.probe({2, 3, 4}).open_side == 8);
    REQUIRE(index.set_cover({8, 3, 4}, 2));
    CHECK(index.probe({8, 3, 4}).open_side == 1);
    CHECK(index.at(at) == owner);
    index.erase_cover_column({0, 0});
    CHECK(index.at(at) == owner);
    CHECK(index.probe({2, 3, 4}).open_side == 8);
    std::vector<entity> owners;
    index.owners_in({0, 0, 0}, owners);
    CHECK(owners == std::vector{owner});
    index.erase({.low = at, .high = at}, owner);
    CHECK(index.probe(at).open_side == 64);
}
