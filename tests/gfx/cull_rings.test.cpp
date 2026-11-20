#include <catch2/catch_test_macros.hpp>

import std;

import vw.core;
import vw.gfx;

using namespace vw;

namespace {

constexpr float32 first_width = 512.0F;
constexpr uint32 all_rings    = gfx::combined_buffer::cull_ring_count;

}  // namespace

TEST_CASE(
    "everything closer than the first ring needs only ring zero", "[cull]"
) {
    REQUIRE(gfx::cull_pipeline::rings_reaching(0.0F, first_width) == 1);
    REQUIRE(gfx::cull_pipeline::rings_reaching(first_width * 0.99F, first_width) == 1);
}

TEST_CASE(
    "each doubling of the reach adds two rings", "[cull]"
) {
    REQUIRE(gfx::cull_pipeline::rings_reaching(first_width, first_width) == 2);
    REQUIRE(gfx::cull_pipeline::rings_reaching(first_width * 1.5F, first_width) == 3);
    REQUIRE(gfx::cull_pipeline::rings_reaching(first_width * 2.0F, first_width) == 4);
    REQUIRE(gfx::cull_pipeline::rings_reaching(first_width * 11.4F, first_width) == 9);
}

TEST_CASE(
    "a reach past the last ring keeps every ring", "[cull]"
) {
    REQUIRE(gfx::cull_pipeline::rings_reaching(first_width * 32.0F, first_width) == all_rings);
    REQUIRE(gfx::cull_pipeline::rings_reaching(50000.0F, first_width) == all_rings);
    REQUIRE(
        gfx::cull_pipeline::rings_reaching(std::numeric_limits<float32>::infinity(), first_width) ==
        all_rings
    );
}

TEST_CASE(
    "the ring count never falls as the reach grows", "[cull]"
) {
    uint32 before = 0;
    for (float32 reach = 0.0F; reach < first_width * 64.0F; reach += 37.0F) {
        const uint32 rings = gfx::cull_pipeline::rings_reaching(reach, first_width);
        REQUIRE(rings >= before);
        REQUIRE(rings >= 1);
        REQUIRE(rings <= all_rings);
        before = rings;
    }
}
