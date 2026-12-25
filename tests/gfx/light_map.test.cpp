#include <catch2/catch_test_macros.hpp>

import std;

import vw.core;
import vw.gfx;
import vw.world;
import vw.world.content;

using namespace vw;

namespace {

auto near(
    float32 a, float32 b
) -> bool {
    return std::abs(a - b) < 1.0e-5F;
}

using content::light_field;
using gfx::light_window;

constexpr uint16 no_entry = 0xFFFF;

struct shown_table {
    std::vector<std::byte> staging = std::vector<std::byte>(light_window::buffer_size);
    std::vector<uint16> entries    = std::vector<uint16>(
        static_cast<std::size_t>(light_window::slot_count) * light_field::page_count, no_entry
    );

    shown_table() {
        light_window::write_shared(staging);
    }

    auto apply(
        const light_window& window
    ) -> void {
        std::set<int32> written;
        for (const auto& copy : window.table_copies()) {
            const vec3i chunk{copy.at.x / 8, copy.at.y / 8, copy.at.z / 8};
            const int32 slot = light_window::slot_of(chunk);
            CHECK(written.insert(slot).second);
            std::memcpy(
                entries.data() + (static_cast<std::size_t>(slot) * light_field::page_count),
                staging.data() + copy.offset,
                light_window::table_bytes
            );
        }
    }

    [[nodiscard]] auto first_of(
        vec3i chunk
    ) const -> uint16 {
        return entries
            [static_cast<std::size_t>(light_window::slot_of(chunk)) * light_field::page_count];
    }
};

auto wanted_level(
    vec3i chunk
) -> uint8 {
    return static_cast<uint8>((((chunk.z % 17) + 17) % 17));
}

auto mixed_field(
    uint8 level
) -> light_field {
    light_field field{level};
    for (int32 page = 1; page <= 60; ++page) {
        const vec3i at{(page & 7) * 8, ((page >> 3) & 7) * 8, (page >> 6) * 8};
        field.set(at.x, at.y, at.z, level == 0 ? uint8{1} : uint8{0});
    }
    return field;
}

auto each_in_window(
    vec3i origin, const std::function<void(vec3i)>& visit
) -> void {
    for (int32 slot = 0; slot < light_window::slot_count; ++slot) {
        visit(light_window::chunk_at(slot, origin));
    }
}

}  // namespace

TEST_CASE(
    "the level at the eye blends smoothly between voxel centres", "[light_map]"
) {
    const auto ramp = [](vec3i at) -> std::optional<uint8> {
        return static_cast<uint8>(std::clamp(at.x, 0, 16));
    };
    CHECK(near(gfx::air_level_around({4.5F, 0.5F, 0.5F}, ramp), 4.0F / 16.0F));
    CHECK(near(gfx::air_level_around({5.0F, 0.5F, 0.5F}, ramp), 4.5F / 16.0F));
    CHECK(near(gfx::air_level_around({5.5F, 0.5F, 0.5F}, ramp), 5.0F / 16.0F));
}

TEST_CASE(
    "rock beside the eye does not darken its level", "[light_map]"
) {
    const auto walled = [](vec3i at) -> std::optional<uint8> {
        return at.x < 0 ? std::nullopt : std::optional<uint8>{uint8{16}};
    };
    CHECK(near(gfx::air_level_around({0.1F, -3.2F, 7.9F}, walled), 1.0F));
}

TEST_CASE(
    "an eye buried in rock reads open sky", "[light_map]"
) {
    const auto rock = [](vec3i) -> std::optional<uint8> { return std::nullopt; };
    CHECK(near(gfx::air_level_around({0.1F, 0.2F, 0.3F}, rock), 1.0F));
}

TEST_CASE(
    "a moved light window never shows the light of a chunk that left it", "[light_map]"
) {
    ecs::world world;
    ecs::world_grid grid{world};
    for (int32 z = -12; z < 20; ++z) {
        for (int32 x = -8; x < 8; ++x) {
            grid.set_air_sky({x, 0, z}, mixed_field(wanted_level({x, 0, z})));
            grid.set_air_sky({x, 1, z}, light_field{wanted_level({x, 1, z})});
        }
    }

    light_window window;
    shown_table shown;
    const auto step = [&](vec3i centre) {
        window.update(&grid, centre, shown.staging);
        shown.apply(window);
    };
    for (int32 frame = 0; frame < 400; ++frame) {
        step({0, 0, 0});
    }

    int32 waited = 0;
    for (int32 frame = 0; frame < 240; ++frame) {
        step({0, 0, frame * 2});
        int32 wrong = 0;
        each_in_window(window.origin(), [&](vec3i chunk) {
            const uint16 entry = shown.first_of(chunk);
            const bool drawn   = (chunk.y == 0 || chunk.y == 1) && chunk.x >= -8 && chunk.x < 8 &&
                chunk.z >= -12 && chunk.z < 20;
            const bool waits = drawn && chunk.y == 0 && entry == light_window::unknown_entry;
            waited += waits ? 1 : 0;
            const uint16 wanted = drawn ? wanted_level(chunk) : light_window::unknown_entry;
            wrong += !waits && entry != wanted ? 1 : 0;
        });
        CHECK(wrong == 0);
    }
    CHECK(waited > 0);
}

TEST_CASE(
    "uniform chunks of a moved light window arrive in the same frame", "[light_map]"
) {
    ecs::world world;
    ecs::world_grid grid{world};
    for (int32 z = -12; z < 20; ++z) {
        for (int32 y = -8; y < 8; ++y) {
            for (int32 x = -8; x < 8; ++x) {
                grid.set_air_sky({x, y, z}, light_field{wanted_level({x, y, z})});
            }
        }
    }

    light_window window;
    shown_table shown;
    for (const int32 z : {0, 64, 128, 512}) {
        window.update(&grid, {0, 0, z}, shown.staging);
        shown.apply(window);
        int32 wrong = 0;
        each_in_window(window.origin(), [&](vec3i chunk) {
            const uint16 wanted = chunk.z < 20 ? wanted_level(chunk) : light_window::unknown_entry;
            wrong += shown.first_of(chunk) != wanted ? 1 : 0;
        });
        CHECK(wrong == 0);
    }
}
