#include <catch2/catch_test_macros.hpp>

import std;

import vw.core;
import vw.world.content;
import vw.world;

using namespace vw;

namespace {

constexpr int32 side = vw::content::voxel_occupancy::side;
constexpr auto sky   = vw::content::light_channel::sky;
constexpr auto block = vw::content::light_channel::block;

class column_fixture {
public:
    explicit column_fixture(
        int32 chunks
    ) {
        for (int32 i = 0; i < chunks; ++i) {
            models_.push_back(std::make_unique<vw::content::model>(ids_, pages_, side, side, side));
        }
    }

    auto set(
        int32 x, int32 y, int32 z, voxel id
    ) -> void {
        models_[static_cast<std::size_t>(y / side)]->set_voxel(x, y % side, z, id);
    }

    auto fill(
        vec3i from, vec3i to, voxel id
    ) -> void {
        for (int32 y = from.y; y <= to.y; ++y) {
            for (int32 z = from.z; z <= to.z; ++z) {
                for (int32 x = from.x; x <= to.x; ++x) {
                    set(x, y, z, id);
                }
            }
        }
    }

    [[nodiscard]] auto light() -> ecs::light_column {
        occupancy_.resize(models_.size());
        occ_.clear();
        emitters_.clear();

        for (std::size_t i = 0; i < models_.size(); ++i) {
            REQUIRE(models_[i]->build_x_rows(occupancy_[i]));
            occ_.push_back(&occupancy_[i]);
            emitters_.push_back(models_[i]->read_view());
        }

        ecs::light_column::neighbourhood around{};
        around[4] = ecs::light_column::column_slice{.occupancy = occ_, .models = emitters_};

        return ecs::light_column{around, material_catalog{}.emission(), {}};
    }

private:
    vw::content::model_identity_pool ids_;
    vw::content::page_pool pages_;
    std::vector<std::unique_ptr<vw::content::model>> models_;
    std::vector<vw::content::voxel_occupancy> occupancy_;
    std::vector<const vw::content::voxel_occupancy*> occ_;
    std::vector<vw::content::content_read_view> emitters_;
};

}  // namespace

TEST_CASE(
    "a lamp lights its own voxel and falls one level a step", "[block_light]"
) {
    column_fixture fixture{1};
    fixture.set(32, 32, 32, voxel{color_ids::amber[8], material_ids::lamp});

    const ecs::light_column light = fixture.light();

    REQUIRE(light.level_at(32, 32, 32, block) == 14);

    REQUIRE(light.level_at(33, 32, 32, block) == 13);
    REQUIRE(light.level_at(34, 32, 32, block) == 12);
    REQUIRE(light.level_at(32, 33, 32, block) == 13);
    REQUIRE(light.level_at(32, 32, 33, block) == 13);

    REQUIRE(light.level_at(45, 32, 32, block) == 1);
    REQUIRE(light.level_at(46, 32, 32, block) == 0);
}

TEST_CASE(
    "lava carries one voxel further than a lamp", "[block_light]"
) {
    column_fixture fixture{1};
    fixture.set(10, 32, 32, voxel{color_ids::red[8], material_ids::fire});

    const ecs::light_column light = fixture.light();

    REQUIRE(light.level_at(10, 32, 32, block) == 15);
    REQUIRE(light.level_at(11, 32, 32, block) == 14);
    REQUIRE(light.level_at(24, 32, 32, block) == 1);
    REQUIRE(light.level_at(25, 32, 32, block) == 0);
}

TEST_CASE(
    "a wall stops block light", "[block_light]"
) {
    column_fixture fixture{1};
    fixture.set(32, 32, 32, voxel{color_ids::amber[8], material_ids::lamp});
    fixture.fill(vec3i{34, 0, 0}, vec3i{34, side - 1, side - 1}, color_ids::gray[8]);

    const ecs::light_column light = fixture.light();

    REQUIRE(light.level_at(33, 32, 32, block) == 13);
    REQUIRE(light.level_at(35, 32, 32, block) == 0);
    REQUIRE(light.level_at(63, 32, 32, block) == 0);
}

TEST_CASE(
    "a world with no emitters has no block light at all", "[block_light]"
) {
    column_fixture fixture{1};
    fixture.fill(vec3i{0, 0, 0}, vec3i{side - 1, 20, side - 1}, color_ids::gray[8]);

    const ecs::light_column light = fixture.light();

    for (int32 y = 0; y < side; y += 7) {
        for (int32 z = 0; z < side; z += 11) {
            for (int32 x = 0; x < side; x += 13) {
                REQUIRE(light.level_at(x, y, z, block) == 0);
            }
        }
    }

    const vw::content::light_field field = light.bake(0, block);
    REQUIRE(field.is_uniform());
    REQUIRE(field.uniform_level() == 0);
}

TEST_CASE(
    "a solid page of lava lights all the way round itself", "[block_light]"
) {
    column_fixture fixture{1};
    fixture.fill(vec3i{8, 8, 8}, vec3i{15, 15, 15}, voxel{color_ids::red[8], material_ids::fire});

    const ecs::light_column light = fixture.light();

    REQUIRE(light.level_at(12, 12, 12, block) == 15);
    REQUIRE(light.level_at(15, 12, 12, block) == 15);

    REQUIRE(light.level_at(16, 12, 12, block) == 14);
    REQUIRE(light.level_at(7, 12, 12, block) == 14);
    REQUIRE(light.level_at(12, 16, 12, block) == 14);
    REQUIRE(light.level_at(12, 7, 12, block) == 14);
    REQUIRE(light.level_at(12, 12, 16, block) == 14);
    REQUIRE(light.level_at(12, 12, 7, block) == 14);

    REQUIRE(light.level_at(17, 12, 12, block) == 13);
}

TEST_CASE(
    "the two channels do not touch each other", "[block_light]"
) {
    column_fixture fixture{1};
    fixture.set(32, 32, 32, voxel{color_ids::amber[8], material_ids::lamp});

    const ecs::light_column light = fixture.light();

    REQUIRE(light.level_at(0, 0, 0, sky) == 15);
    REQUIRE(light.level_at(0, 0, 0, block) == 0);

    REQUIRE(light.level_at(33, 32, 32, sky) == 15);
    REQUIRE(light.level_at(33, 32, 32, block) == 13);
}

TEST_CASE(
    "a baked block field reads back what was flooded", "[block_light]"
) {
    column_fixture fixture{1};
    fixture.set(20, 30, 40, voxel{color_ids::amber[8], material_ids::lamp});
    fixture.set(50, 10, 12, voxel{color_ids::red[8], material_ids::fire});

    const ecs::light_column light = fixture.light();

    const vw::content::light_field baked_block = light.bake(0, block);
    const vw::content::light_field baked_sky   = light.bake(0, sky);

    REQUIRE_FALSE(baked_block.is_uniform());

    for (int32 y = 0; y < side; ++y) {
        for (int32 z = 0; z < side; ++z) {
            for (int32 x = 0; x < side; ++x) {
                if (baked_block.level_at(x, y, z) != light.level_at(x, y, z, block)) {
                    FAIL("block channel differs at " << x << "," << y << "," << z);
                }
                if (baked_sky.level_at(x, y, z) != light.level_at(x, y, z, sky)) {
                    FAIL("sky channel differs at " << x << "," << y << "," << z);
                }
            }
        }
    }
}
