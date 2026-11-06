#include <catch2/catch_test_macros.hpp>

import std;
import vw.core;

TEST_CASE("the engine build identifies its version and build type", "[build_info]") {
    CHECK_FALSE(vw::build_info::version.empty());
    CHECK(vw::build_info::version.find(' ') == std::string_view::npos);
    CHECK_FALSE(vw::build_info::build_type.empty());
    CHECK(vw::build_info::build_type.find(' ') == std::string_view::npos);
    CHECK(vw::build_info::build_type.find_first_of("ABCDEFGHIJKLMNOPQRSTUVWXYZ") == std::string_view::npos);
}

TEST_CASE("the engine build string can be used independently of an application", "[build_info]") {
    const auto expected = std::format(
        "vw_engine {}-{}", vw::build_info::version, vw::build_info::build_type
    );

    CHECK(vw::build_info::to_string() == expected);
}
