#include <catch2/catch_test_macros.hpp>

import std;
import vw.core;

TEST_CASE(
    "string_map looks up string views through core", "[types]"
) {
    vw::string_map<vw::uint32> values;
    values.emplace("chunk", 42);
    const std::string_view key = "chunk";
    const auto found           = values.find(key);
    REQUIRE(found != values.end());
    CHECK(found->second == 42);
    CHECK(values.find(std::string_view{"missing"}) == values.end());
}
