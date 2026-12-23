#include <catch2/catch_test_macros.hpp>

import std;
import vw.core;
import vw.world.content;

using namespace vw;
using vw::content::light_field;

TEST_CASE(
    "a uniform field opens one page when a voxel changes", "[light_field]"
) {
    light_field field{15};
    const uint64 before = field.revision();

    field.set({10, 20, 30}, 9);

    CHECK_FALSE(field.is_uniform());
    CHECK(field.mixed_pages() == 1);
    CHECK(field.level_at(10, 20, 30) == 9);
    CHECK(field.level_at(11, 20, 30) == 15);
    CHECK(field.level_at(0, 0, 0) == 15);
    CHECK(field.revision() > before);
}

TEST_CASE(
    "setting the level a voxel already has changes nothing", "[light_field]"
) {
    light_field field{4};
    const uint64 before = field.revision();

    field.set({1, 2, 3}, 4);

    CHECK(field.is_uniform());
    CHECK(field.revision() == before);
}

TEST_CASE(
    "a page that evens out folds back into one level", "[light_field]"
) {
    light_field field{15};
    field.set({0, 0, 0}, 3);
    field.set({63, 63, 63}, 3);
    CHECK(field.mixed_pages() == 2);

    field.set({0, 0, 0}, 15);
    field.settle();
    CHECK(field.mixed_pages() == 1);
    CHECK(field.level_at(0, 0, 0) == 15);

    field.set({63, 63, 63}, 15);
    field.settle();
    CHECK(field.is_uniform());
    CHECK(field.uniform_level() == 15);
}

TEST_CASE(
    "fields compare by levels, not by page order", "[light_field]"
) {
    light_field first{0};
    first.set({1, 1, 1}, 5);
    first.set({40, 40, 40}, 6);

    light_field second{0};
    second.set({40, 40, 40}, 6);
    second.set({1, 1, 1}, 5);

    CHECK(first == second);

    second.set({1, 1, 1}, 4);
    CHECK_FALSE(first == second);
}
