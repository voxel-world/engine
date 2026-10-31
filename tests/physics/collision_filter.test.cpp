#include <catch2/catch_test_macros.hpp>

import std;

import vw.core;
import vw.physics;

using namespace vw;

namespace {

constexpr uint32 first_category  = 1U << 3U;
constexpr uint32 second_category = 1U << 27U;

auto filter_responding(
    uint32 own, uint32 other, physics::collision_response response
) -> physics::collision_filter {
    return {
        .category     = own,
        .block_mask   = response == physics::collision_response::block ? other : 0U,
        .overlap_mask = response == physics::collision_response::overlap ? other : 0U,
        .mode         = physics::collision_mode::both,
    };
}

auto filter_error_of(
    const physics::collision_filter& filter
) -> physics::collision_filter_error {
    const auto validation = physics::validate_collision_filter(filter);
    REQUIRE_FALSE(validation.has_value());
    return validation.error();
}

}  // namespace

TEST_CASE(
    "collision pairs resolve all nine responses symmetrically", "[physics][collision]"
) {
    constexpr std::array responses{
        physics::collision_response::ignore,
        physics::collision_response::overlap,
        physics::collision_response::block,
    };
    constexpr std::array<std::array<physics::collision_response, 3>, 3> expected{{
        {physics::collision_response::ignore,
         physics::collision_response::ignore,
         physics::collision_response::ignore},
        {physics::collision_response::ignore,
         physics::collision_response::overlap,
         physics::collision_response::overlap},
        {physics::collision_response::ignore,
         physics::collision_response::overlap,
         physics::collision_response::block},
    }};

    for (uint32 first = 0; first < responses.size(); ++first) {
        for (uint32 second = 0; second < responses.size(); ++second) {
            const auto a = filter_responding(first_category, second_category, responses[first]);
            const auto b = filter_responding(second_category, first_category, responses[second]);
            CAPTURE(first, second);
            REQUIRE(physics::validate_collision_filter(a).has_value());
            REQUIRE(physics::validate_collision_filter(b).has_value());
            CHECK(physics::resolve_pair(a, b) == expected[first][second]);
            CHECK(physics::resolve_pair(b, a) == expected[first][second]);
        }
    }
}

TEST_CASE(
    "collision categories are one bit and masks cannot contradict each other",
    "[physics][collision]"
) {
    physics::collision_filter filter{.category = first_category};
    REQUIRE(physics::validate_collision_filter(filter).has_value());
    filter.category = 0;
    CHECK(filter_error_of(filter) == physics::collision_filter_error::invalid_category);
    filter.category = first_category | second_category;
    CHECK(filter_error_of(filter) == physics::collision_filter_error::invalid_category);
    filter.category = 1U << 31U;
    REQUIRE(physics::validate_collision_filter(filter).has_value());
    filter.block_mask   = second_category;
    filter.overlap_mask = second_category;
    CHECK(filter_error_of(filter) == physics::collision_filter_error::overlapping_masks);
    filter.overlap_mask = first_category;
    CHECK(physics::validate_collision_filter(filter).has_value());
}

TEST_CASE(
    "collision participation modes gate queries and physics independently", "[physics][collision]"
) {
    constexpr std::array modes{
        physics::collision_mode::disabled,
        physics::collision_mode::queries,
        physics::collision_mode::physics,
        physics::collision_mode::both,
    };
    constexpr std::array query_enabled{false, true, false, true};
    constexpr std::array simulation_enabled{false, false, true, true};

    for (uint32 first = 0; first < modes.size(); ++first) {
        CAPTURE(first);
        CHECK(physics::queries_enabled(modes[first]) == query_enabled[first]);
        CHECK(physics::physics_enabled(modes[first]) == simulation_enabled[first]);
        auto a =
            filter_responding(first_category, second_category, physics::collision_response::block);
        a.mode = modes[first];
        REQUIRE(physics::validate_collision_filter(a).has_value());
        for (uint32 second = 0; second < modes.size(); ++second) {
            CAPTURE(second);
            auto b = filter_responding(
                second_category, first_category, physics::collision_response::block
            );
            b.mode = modes[second];
            CHECK(physics::resolve_pair(a, b) == physics::collision_response::block);
            CHECK(
                physics::blocks_physics(a, b) ==
                (simulation_enabled[first] && simulation_enabled[second])
            );
            CHECK(
                physics::matches_query_profile(
                    a, b, physics::response_bit(physics::collision_response::block)
                ) == (query_enabled[first] && query_enabled[second])
            );
        }
    }
}

TEST_CASE(
    "collision event subscriptions require their corresponding participation",
    "[physics][collision]"
) {
    physics::collision_filter filter{
        .category       = first_category,
        .mode           = physics::collision_mode::queries,
        .overlap_events = true,
    };
    REQUIRE(physics::validate_collision_filter(filter).has_value());
    filter.contact_events = true;
    CHECK(
        filter_error_of(filter) == physics::collision_filter_error::contact_events_without_physics
    );
    filter.mode = physics::collision_mode::physics;
    CHECK(
        filter_error_of(filter) == physics::collision_filter_error::overlap_events_without_queries
    );
    filter.overlap_events = false;
    REQUIRE(physics::validate_collision_filter(filter).has_value());
    filter.mode = physics::collision_mode::disabled;
    CHECK_FALSE(physics::validate_collision_filter(filter).has_value());
    filter.contact_events = false;
    REQUIRE(physics::validate_collision_filter(filter).has_value());
    filter.mode           = physics::collision_mode::both;
    filter.overlap_events = true;
    filter.contact_events = true;
    CHECK(physics::validate_collision_filter(filter).has_value());
    filter.mode = static_cast<physics::collision_mode>(255U);
    CHECK(filter_error_of(filter) == physics::collision_filter_error::invalid_mode);
    CHECK_FALSE(physics::queries_enabled(filter.mode));
    CHECK_FALSE(physics::physics_enabled(filter.mode));
}

TEST_CASE(
    "directed category queries require no reciprocal permission", "[physics][collision]"
) {
    physics::collision_filter passive{
        .category = second_category,
        .mode     = physics::collision_mode::queries,
    };
    CHECK(physics::matches_query_mask(passive, second_category));
    CHECK(physics::matches_query_mask(passive, first_category | second_category));
    CHECK_FALSE(physics::matches_query_mask(passive, 0U));
    CHECK_FALSE(physics::matches_query_mask(passive, first_category));
    passive.mode = physics::collision_mode::physics;
    CHECK_FALSE(physics::matches_query_mask(passive, second_category));
    passive.mode = physics::collision_mode::disabled;
    CHECK_FALSE(physics::matches_query_mask(passive, second_category));
    passive.mode = physics::collision_mode::both;
    CHECK(physics::matches_query_mask(passive, second_category));
}

TEST_CASE(
    "profile queries select overlap and block reactions explicitly", "[physics][collision]"
) {
    const auto overlaps = physics::response_bit(physics::collision_response::overlap);
    const auto blocks   = physics::response_bit(physics::collision_response::block);
    const auto both     = static_cast<physics::collision_response_mask>(overlaps | blocks);
    const auto source =
        filter_responding(first_category, second_category, physics::collision_response::block);
    auto target =
        filter_responding(second_category, first_category, physics::collision_response::overlap);

    CHECK(physics::matches_query_profile(source, target, overlaps));
    CHECK(physics::matches_query_profile(source, target, both));
    CHECK_FALSE(physics::matches_query_profile(source, target, blocks));
    CHECK_FALSE(physics::matches_query_profile(source, target, 0U));
    CHECK_FALSE(physics::blocks_physics(source, target));

    target = filter_responding(second_category, first_category, physics::collision_response::block);
    CHECK(physics::matches_query_profile(source, target, blocks));
    CHECK(physics::matches_query_profile(source, target, both));
    CHECK_FALSE(physics::matches_query_profile(source, target, overlaps));
    CHECK(physics::blocks_physics(source, target));

    target =
        filter_responding(second_category, first_category, physics::collision_response::ignore);
    CHECK_FALSE(physics::matches_query_profile(source, target, both));
    CHECK_FALSE(physics::matches_query_profile(source, target, std::numeric_limits<uint8>::max()));
    CHECK_FALSE(physics::blocks_physics(source, target));
}

TEST_CASE(
    "collision event flags do not grant reactions or enable a passive subscription",
    "[physics][collision]"
) {
    auto source =
        filter_responding(first_category, second_category, physics::collision_response::overlap);
    auto passive =
        filter_responding(second_category, first_category, physics::collision_response::block);
    source.mode           = physics::collision_mode::queries;
    source.overlap_events = true;
    passive.mode          = physics::collision_mode::queries;
    REQUIRE(physics::validate_collision_filter(source).has_value());
    REQUIRE(physics::validate_collision_filter(passive).has_value());
    const auto overlaps = physics::response_bit(physics::collision_response::overlap);
    CHECK(physics::matches_query_profile(source, passive, overlaps));
    CHECK_FALSE(passive.overlap_events);
    passive.block_mask = 0U;
    CHECK_FALSE(physics::matches_query_profile(source, passive, overlaps));
    passive.overlap_events = true;
    CHECK_FALSE(physics::matches_query_profile(source, passive, overlaps));
}
