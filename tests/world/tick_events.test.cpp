#include <catch2/catch_test_macros.hpp>

import std;

import vw.core;
import vw.world;

using namespace vw;
using namespace vw::ecs;

namespace {

struct ring_event final {
    uint64 tick = 0;
};

struct other_event final {
    int32 value = 0;
};

class ringer_system final {
public:
    static constexpr std::string_view system_name = "ringer";

    explicit ringer_system(
        world& w
    )
        : world_{&w} {}

    auto update(
        float32
    ) -> void {
        world_->post_tick_event(ring_event{.tick = world_->tick_count()});
    }

private:
    world* world_;
};

class listener_system final {
public:
    static constexpr std::string_view system_name = "listener";

    explicit listener_system(
        world& w
    )
        : world_{&w} {}

    auto update(
        float32
    ) -> void {
        for (const ring_event& one : world_->tick_events<ring_event>(cursor_)) {
            heard.push_back({.tick = one.tick, .heard_at = world_->tick_count()});
        }
    }

    struct heard_ring final {
        uint64 tick     = 0;
        uint64 heard_at = 0;
    };

    std::vector<heard_ring> heard;

private:
    world* world_;
    tick_event_cursor cursor_;
};

auto ticks_of(
    std::span<const ring_event> events
) -> std::vector<uint64> {
    std::vector<uint64> ticks;
    for (const ring_event& one : events) {
        ticks.push_back(one.tick);
    }
    return ticks;
}

}  // namespace

TEST_CASE(
    "a reader once a frame gets each tick's events once, however many ticks the frame holds",
    "[world][tick_events]"
) {
    world w;
    w.add_system<ringer_system>(tick_stage::react);
    tick_event_cursor frame;

    w.update(2.0F / 60.0F + 0.001F);
    CHECK(ticks_of(w.tick_events<ring_event>(frame)) == std::vector<uint64>{1, 2});

    w.update(0.0F);
    CHECK(w.tick_events<ring_event>(frame).empty());

    w.update(1.0F / 60.0F);
    CHECK(ticks_of(w.tick_events<ring_event>(frame)) == std::vector<uint64>{3});
}

TEST_CASE(
    "a reader running before the writer in the tick hears it on the next tick, and nothing is lost",
    "[world][tick_events]"
) {
    world w;
    auto& early = w.add_system<listener_system>(tick_stage::intent);
    w.add_system<ringer_system>(tick_stage::intent);

    for (int32 tick = 0; tick < 4; ++tick) {
        w.step();
    }

    REQUIRE(early.heard.size() == 3);
    for (const auto& one : early.heard) {
        CHECK(one.heard_at == one.tick + 1);
    }
}

TEST_CASE(
    "two cursors read one channel each on its own", "[world][tick_events]"
) {
    world w;
    w.add_system<ringer_system>(tick_stage::react);
    tick_event_cursor first;
    tick_event_cursor second;

    w.step();
    CHECK(w.tick_events<ring_event>(first).size() == 1);
    w.step();
    CHECK(w.tick_events<ring_event>(first).size() == 1);
    CHECK(w.tick_events<ring_event>(second).size() == 2);
    CHECK(w.tick_events<other_event>(first).empty());
}

TEST_CASE(
    "an event posted between ticks belongs to the next tick and is kept as long as that tick's",
    "[world][tick_events]"
) {
    world w;
    w.post_tick_event(other_event{.value = 7});
    for (uint64 tick = 0; tick < tick_event_kept_ticks; ++tick) {
        w.step();
    }
    tick_event_cursor kept;
    const auto still = w.tick_events<other_event>(kept);
    REQUIRE(still.size() == 1);
    CHECK(still.front().value == 7);

    w.step();
    tick_event_cursor fresh;
    CHECK(w.tick_events<other_event>(fresh).empty());
    CHECK(w.tick_events<other_event>(kept).empty());
}

TEST_CASE(
    "a channel forgets an event a second after its tick", "[world][tick_events]"
) {
    world w;
    w.add_system<ringer_system>(tick_stage::react);
    tick_event_cursor late;

    for (uint64 tick = 0; tick < tick_event_kept_ticks + 5; ++tick) {
        w.step();
    }
    const auto left = ticks_of(w.tick_events<ring_event>(late));
    REQUIRE(left.size() == tick_event_kept_ticks);
    CHECK(left.front() == 6);
    CHECK(left.back() == tick_event_kept_ticks + 5);
}
