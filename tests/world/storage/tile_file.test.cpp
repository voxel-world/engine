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
