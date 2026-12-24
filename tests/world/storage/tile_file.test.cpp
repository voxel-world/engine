#include <catch2/catch_test_macros.hpp>

import std;
import vw.core;
import vw.world.content;

using namespace vw;
using namespace vw::content;

namespace {

auto sample_image() -> tile_image {
    tile_image image;
    image.coord    = {-3, 5};
    image.catalogs = {
        {.name = "colors", .version = {1, 0}},
        {.name = "items", .version = {2, 4}},
    };
    image.put(
        40,
        encoded_chunk{
            .kind    = stored_chunk_kind::uniform,
            .uniform = {.value = voxel{color_id{70}, material_id{2}}, .state = {}, .sky = 0},
            .frame   = {}
        }
    );
    image.put(3, encoded_chunk{.kind = stored_chunk_kind::data, .uniform = {}, .frame = {7, 8, 9}});
    image.other_sections.push_back({.tag = section_tag("FUTR"), .bytes = {1, 2, 3}});
    return image;
}

}  // namespace

TEST_CASE(
    "a tile image round-trips and keeps unknown sections", "[storage][tile]"
) {
    const auto image = sample_image();
    REQUIRE(image.chunks.front().slot == 3);
    const auto bytes    = write_tile_image(image);
    const auto restored = read_tile_image(bytes);
    REQUIRE(restored);
    REQUIRE(*restored == image);
    REQUIRE(restored->find(40) != nullptr);
    REQUIRE(restored->find(41) == nullptr);
    REQUIRE(restored->stored_bytes() == 3);
}

TEST_CASE(
    "a tile of another format major is refused", "[storage][tile]"
) {
    auto bytes          = write_tile_image(sample_image());
    bytes[4]            = static_cast<uint8>(tile_format_current.major + 1);
    const auto restored = read_tile_image(bytes);
    REQUIRE_FALSE(restored);
    REQUIRE(restored.error() == store_error::foreign_version);
}

TEST_CASE(
    "a truncated or foreign tile file is malformed", "[storage][tile]"
) {
    auto bytes = write_tile_image(sample_image());
    bytes.resize(bytes.size() - 2);
    REQUIRE(read_tile_image(bytes).error() == store_error::malformed);
    const std::vector<uint8> other{'P', 'N', 'G', 0, 1, 0};
    REQUIRE(read_tile_image(other).error() == store_error::malformed);
}

TEST_CASE(
    "erasing a chunk leaves known air without bytes", "[storage][tile]"
) {
    auto image = sample_image();
    image.erase(3);
    REQUIRE(image.find(3) == nullptr);
    REQUIRE(image.stored_bytes() == 0);
    const auto restored = read_tile_image(write_tile_image(image));
    REQUIRE(restored);
    REQUIRE(restored->chunks.size() == 1);
}

TEST_CASE(
    "a tile keeps its region raster", "[storage][tile][regions]"
) {
    auto image = sample_image();
    region_raster regions;
    regions.set(0, 0, 7);
    regions.set(region_raster_side - 1, region_raster_side - 1, 65000);
    regions.set(5, 9, void_region);
    image.regions       = regions;
    const auto restored = read_tile_image(write_tile_image(image));
    REQUIRE(restored);
    REQUIRE(restored->regions);
    REQUIRE(*restored->regions == regions);
    REQUIRE(restored->other_sections.size() == 1);
}

TEST_CASE(
    "a tile of format 1.0 without regions is still read", "[storage][tile][regions]"
) {
    auto bytes          = write_tile_image(sample_image());
    bytes[6]            = 0;
    bytes[7]            = 0;
    const auto restored = read_tile_image(bytes);
    REQUIRE(restored);
    REQUIRE(restored->version == tile_format_version{1, 0});
    REQUIRE_FALSE(restored->regions);
}

TEST_CASE(
    "a damaged region raster makes the tile malformed", "[storage][tile][regions]"
) {
    auto image    = sample_image();
    image.regions = region_raster{};
    auto bytes    = write_tile_image(image);
    const auto at = std::ranges::search(bytes, std::array<uint8, 4>{'R', 'E', 'G', 'N'});
    REQUIRE_FALSE(at.empty());
    const auto offset = static_cast<std::size_t>(at.begin() - bytes.begin()) + 8;
    bytes[offset]     = 31;
    REQUIRE(read_tile_image(bytes).error() == store_error::malformed);
}

TEST_CASE(
    "the tile directory names exactly the stored slots", "[storage][tile][directory]"
) {
    const auto image     = sample_image();
    const auto directory = image.directory();
    REQUIRE(directory.data_count() + directory.stone_count() == 2);
    const auto held = [&](vec3i chunk) {
        return !directory.at_chunk(chunk).air().has(chunk.y);
    };
    REQUIRE(held(chunk_of_slot(image.coord, 3)));
    REQUIRE_FALSE(held(chunk_of_slot(image.coord, 41)));
    const vec3i stored = chunk_of_slot(image.coord, 40);
    REQUIRE(held(stored));
    REQUIRE_FALSE(held(stored + vec3i{0, 1, 0}));
    REQUIRE_FALSE(directory.at_chunk(stored).data().has(world_chunk_max_y + 1));
}

TEST_CASE(
    "the world is 64 by 64 tiles around the origin", "[storage][bounds]"
) {
    REQUIRE(inside_world_tiles({world_tile_min, world_tile_max}));
    REQUIRE_FALSE(inside_world_tiles({world_tile_min - 1, 0}));
    REQUIRE_FALSE(inside_world_tiles({0, world_tile_max + 1}));
    REQUIRE(world_tile_max - world_tile_min + 1 == world_tiles_side);
    const int32 edge_column = (world_tile_max + 1) * tile_chunks;
    REQUIRE(inside_world_columns({edge_column - 1, 0}));
    REQUIRE_FALSE(inside_world_columns({edge_column, 0}));
    REQUIRE(inside_world({0, world_chunk_min_y, 0}));
    REQUIRE_FALSE(inside_world({0, world_chunk_min_y - 1, 0}));
    REQUIRE_FALSE(inside_world({-edge_column - 1, 0, 0}));
}
