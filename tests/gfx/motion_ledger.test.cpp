#include <catch2/catch_test_macros.hpp>

import std;

import vw.core;
import vw.gfx;

using namespace vw;

TEST_CASE(
    "only the first move of a frame keeps the shown matrix as the previous one", "[motion]"
) {
    gfx::motion_ledger<uint32> ledger;

    CHECK(ledger.moves(7));
    CHECK_FALSE(ledger.moves(7));
    CHECK(ledger.moves(8));
}

TEST_CASE(
    "an instance rests one frame after its last move", "[motion]"
) {
    gfx::motion_ledger<uint32> ledger;

    CHECK(ledger.moves(7));
    CHECK(ledger.settle().empty());

    const std::vector<uint32> resting = ledger.settle();
    CHECK(resting == std::vector<uint32>{7});

    CHECK(ledger.settle().empty());
    CHECK(ledger.moving() == 0);
}

TEST_CASE(
    "an instance moving every frame never rests", "[motion]"
) {
    gfx::motion_ledger<uint32> ledger;

    for (int32 frame = 0; frame < 4; ++frame) {
        CHECK(ledger.moves(3));
        CHECK(ledger.settle().empty());
    }

    CHECK(ledger.settle() == std::vector<uint32>{3});
}

TEST_CASE(
    "a freed instance never rests", "[motion]"
) {
    gfx::motion_ledger<uint32> ledger;

    CHECK(ledger.moves(5));
    CHECK(ledger.settle().empty());
    ledger.forget(5);

    CHECK(ledger.settle().empty());
}

TEST_CASE(
    "instances that could not rest are offered again the next frame", "[motion]"
) {
    gfx::motion_ledger<uint32> ledger;

    CHECK(ledger.moves(1));
    CHECK(ledger.moves(2));
    CHECK(ledger.settle().empty());

    const std::vector<uint32> resting = ledger.settle();
    REQUIRE(resting.size() == 2);
    ledger.keep(std::span{resting}.subspan(1));

    CHECK(ledger.settle() == std::vector<uint32>{resting[1]});
}

TEST_CASE(
    "a kept instance that moves again waits for its next still frame", "[motion]"
) {
    gfx::motion_ledger<uint32> ledger;

    CHECK(ledger.moves(4));
    CHECK(ledger.settle().empty());
    const std::vector<uint32> resting = ledger.settle();
    ledger.keep(resting);

    CHECK(ledger.moves(4));
    CHECK(ledger.settle().empty());
    CHECK(ledger.settle() == std::vector<uint32>{4});
}
