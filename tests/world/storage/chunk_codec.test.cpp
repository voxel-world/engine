#include <catch2/catch_test_macros.hpp>

import std;
import vw.core;
import vw.world.content;

using namespace vw;
using namespace vw::content;

namespace {

constexpr int32 units = 16;

auto ground_chunk() -> model_draft {
    auto draft = model_draft::create(vec3i{64}, units);
    REQUIRE(draft);
    for (int32 z = 0; z < 64; ++z) {
        for (int32 x = 0; x < 64; ++x) {
            const int32 height = 20 + ((x * 3 + z * 5) % 11);
            for (int32 y = 0; y < height; ++y) {
                const auto shade = static_cast<uint8>(23 + (y % 4));
                REQUIRE(draft->set_voxel({x, y, z}, voxel{color_id{shade}, material_id{2}}));
            }
        }
    }
    REQUIRE(draft->set_state({3, 3, 3}, voxel_state{5}));
    static_cast<void>(draft->compact_pages());
    return std::move(*draft);
}

auto noisy_chunk() -> model_draft {
    auto draft = model_draft::create(vec3i{64}, units);
    REQUIRE(draft);
    for (int32 z = 0; z < 64; ++z) {
        for (int32 y = 0; y < 8; ++y) {
            for (int32 x = 0; x < 64; ++x) {
                const auto value = static_cast<uint8>(1 + ((x * 7 + y * 13 + z * 29) % 80));
                REQUIRE(draft->set_voxel({x, y, z}, voxel{color_id{value}, material_id{1}}));
            }
        }
    }
    static_cast<void>(draft->compact_pages());
    return std::move(*draft);
}

auto require_same_voxels(
    model_view expected, model_view actual
) -> void {
    REQUIRE(actual.size() == expected.size());
    REQUIRE(actual.world_units_per_voxel() == expected.world_units_per_voxel());
    for (int32 z = 0; z < 64; ++z) {
        for (int32 y = 0; y < 64; ++y) {
            for (int32 x = 0; x < 64; ++x) {
                if (actual.voxel_at({x, y, z}) != expected.voxel_at({x, y, z}) ||
                    actual.state_at({x, y, z}) != expected.state_at({x, y, z})) {
                    FAIL("voxel differs at " << x << " " << y << " " << z);
                }
            }
        }
    }
}

auto sky_over_ground() -> light_field {
    light_field sky{light_field::max_level};
    for (int32 z = 0; z < 64; ++z) {
        for (int32 x = 0; x < 64; ++x) {
            for (int32 y = 0; y < 30; ++y) {
                sky.set(x, y, z, static_cast<uint8>(std::max(0, y - 18)));
            }
        }
    }
    sky.settle();
    return sky;
}

}  // namespace

TEST_CASE(
    "a stored chunk round-trips voxels, states, sky, cover and fixtures", "[storage][chunk]"
) {
    const auto voxels = ground_chunk();
    const auto sky    = sky_over_ground();
    const std::array<cover_layer::entry, 2> cover_entries{
        cover_layer::entry{.support = {4, 25, 9}, .form = 3},
        cover_layer::entry{.support = {60, 22, 1}, .form = 1},
    };
    const cover_layer cover{cover_entries};
    const std::vector<fixture_record> fixtures{
        {.kind = "torch", .cell = {4, 26, 9}, .rotation = 2, .variant = 1, .blocks = {}},
        {.kind     = "chest",
         .cell     = {10, 30, 12},
         .rotation = 1,
         .variant  = 0,
         .blocks   = {
             {.tag = "chest", .version = 1, .bytes = {1, 2, 3, 4}},
             {.tag = "mod.unknown", .version = 7, .bytes = {9}}
         }},
    };

    const auto encoded = encode_chunk({
        .voxels   = voxels.read(),
        .sky      = &sky,
        .cover    = &cover,
        .fixtures = fixtures,
    });
    REQUIRE(encoded);
    REQUIRE(encoded->kind == stored_chunk_kind::data);

    const auto decoded = decode_chunk(*encoded, units);
    REQUIRE(decoded);
    require_same_voxels(voxels.read(), decoded->voxels.read());
    REQUIRE(decoded->sky.has_value());
    for (int32 y = 0; y < 64; ++y) {
        REQUIRE(decoded->sky->level_at(5, y, 7) == sky.level_at(5, y, 7));
    }
    REQUIRE(decoded->cover.form_at({4, 25, 9}) == 3);
    REQUIRE(decoded->cover.form_at({60, 22, 1}) == 1);
    REQUIRE(decoded->cover.size() == 2);
    REQUIRE(decoded->fixtures == fixtures);
}

TEST_CASE(
    "small pages stay coded after decoding", "[storage][chunk]"
) {
    const auto voxels  = ground_chunk();
    const auto encoded = encode_chunk({.voxels = voxels.read()});
    REQUIRE(encoded);
    const auto decoded = decode_chunk(*encoded, units);
    REQUIRE(decoded);
    const auto page = decoded->voxels.read().page_at({0, 2, 0});
    REQUIRE(page.colors.coded != nullptr);
    REQUIRE_FALSE(decoded->sky.has_value());
}

TEST_CASE(
    "pages with many colors survive the raw path", "[storage][chunk]"
) {
    const auto voxels = noisy_chunk();
    REQUIRE(voxels.read().page_at({0, 0, 0}).colors.coded == nullptr);
    const auto encoded = encode_chunk({.voxels = voxels.read()});
    REQUIRE(encoded);
    const auto decoded = decode_chunk(*encoded, units);
    REQUIRE(decoded);
    require_same_voxels(voxels.read(), decoded->voxels.read());
}

TEST_CASE(
    "a chunk of one voxel and one sky level is stored without a frame", "[storage][chunk]"
) {
    auto stone = model_draft::create(vec3i{64}, units);
    REQUIRE(stone);
    REQUIRE(stone->fill(voxel{color_id{70}, material_id{2}}));
    const light_field dark{0};
    const auto encoded = encode_chunk({.voxels = stone->read(), .sky = &dark});
    REQUIRE(encoded);
    REQUIRE(encoded->kind == stored_chunk_kind::uniform);
    REQUIRE(encoded->frame.empty());
    REQUIRE(encoded->uniform.value == voxel{color_id{70}, material_id{2}});
    REQUIRE(encoded->uniform.sky == uint8{0});

    const auto decoded = decode_chunk(*encoded, units);
    REQUIRE(decoded);
    REQUIRE(decoded->voxels.read().voxel_at({63, 0, 31}) == voxel{color_id{70}, material_id{2}});
    REQUIRE(decoded->sky.has_value());
    REQUIRE(decoded->sky->is_uniform());
    REQUIRE(decoded->sky->uniform_level() == 0);
}

TEST_CASE(
    "a damaged frame is reported instead of decoded", "[storage][chunk]"
) {
    const auto voxels = ground_chunk();
    auto encoded      = encode_chunk({.voxels = voxels.read()});
    REQUIRE(encoded);
    encoded->frame.resize(encoded->frame.size() / 2);
    REQUIRE_FALSE(decode_chunk(*encoded, units));

    encoded_chunk garbage{.kind = stored_chunk_kind::data, .uniform = {}, .frame = {1, 2, 3, 4, 5}};
    REQUIRE_FALSE(decode_chunk(garbage, units));
}

TEST_CASE(
    "chunk slots cover the whole world height of a tile", "[storage][format]"
) {
    REQUIRE(chunk_slot({0, world_chunk_min_y, 0}) == uint16{0});
    REQUIRE(chunk_slot({7, world_chunk_max_y, 7}) == uint16{tile_slot_count - 1});
    REQUIRE_FALSE(chunk_slot({0, world_chunk_max_y + 1, 0}));
    REQUIRE_FALSE(chunk_slot({0, world_chunk_min_y - 1, 0}));
    REQUIRE(tile_of_chunk({-1, 0, -9}) == tile_coord{-1, -2});
    REQUIRE(tile_of_chunk({8, 0, 7}) == tile_coord{1, 0});
    for (const vec3i chunk : {vec3i{-1, 47, -9}, vec3i{13, -64, 2}, vec3i{0, 63, -8}}) {
        const auto slot = chunk_slot(chunk);
        REQUIRE(slot);
        REQUIRE(chunk_of_slot(tile_of_chunk(chunk), *slot) == chunk);
    }
    STATIC_REQUIRE(tile_slot_count <= (1 << 13));
}
