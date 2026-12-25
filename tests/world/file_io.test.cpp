#include <catch2/catch_test_macros.hpp>

import std;
import vw.core;
import vw.world;
import vw.game.worldgen;
import vw.testing.scratch;

namespace {

class world_file_workspace final {
public:
    [[nodiscard]] auto path() const -> const std::filesystem::path& {
        return scratch_.path();
    }

private:
    vw::testing::scratch_directory scratch_{"world-files"};
};

}  // namespace

TEST_CASE(
    "world file parse failures retain unicode paths", "[world][files]"
) {
    const world_file_workspace workspace;
    const auto path = workspace.path() / std::filesystem::path{u8"世界-настройки.json"};
    REQUIRE(vw::fs::write_text(path, "{"));
    const auto collision = vw::ecs::collision_catalog::load(path);
    REQUIRE_FALSE(collision);
    const auto terrain = vw::game::load_terrain_settings(path, vw::default_voxel_catalog(), {});
    REQUIRE_FALSE(terrain);
    const auto utf8 = path.generic_u8string();
    const std::string name{utf8.begin(), utf8.end()};
    CHECK(collision.error().find(name) != std::string::npos);
    CHECK(terrain.error().find(name) != std::string::npos);
}

TEST_CASE(
    "terrain settings replace and reload a unicode file", "[world][files]"
) {
    const world_file_workspace workspace;
    const auto path     = workspace.path() / std::filesystem::path{u8"世界-рельеф.json"};
    const auto& palette = vw::default_voxel_catalog();
    const vw::game::terrain_params source;
    REQUIRE(vw::fs::write_text(path, "previous contents"));
    REQUIRE(vw::game::save_terrain_settings(path, source, palette));
    const auto loaded = vw::game::load_terrain_settings(path, palette, {});
    REQUIRE(loaded);
    CHECK(
        vw::game::dump_terrain_settings(*loaded, palette) ==
        vw::game::dump_terrain_settings(source, palette)
    );
    CHECK(
        std::distance(
            std::filesystem::directory_iterator{workspace.path()},
            std::filesystem::directory_iterator{}
        ) == 1
    );
}
