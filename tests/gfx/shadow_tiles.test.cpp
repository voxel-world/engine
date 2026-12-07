#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

import std;
import vw.core;
import vw.gfx;

using namespace vw;
using Catch::Approx;

namespace {

auto light_at(
    vec3f centre, float32 reach = 10.0F
) -> gfx::gpu_light_source {
    return {
        .low    = centre,
        .kind   = gfx::light_source_kind::point,
        .high   = centre,
        .reach  = reach,
        .centre = centre,
        .power  = 1.0F,
        .voxels = 1,
    };
}

auto layers_of(
    const gfx::shadow_tile_planner& planner, uint32 record
) -> std::vector<uint32> {
    std::vector<uint32> layers;
    for (const gfx::shadow_job_order& job : planner.jobs()) {
        if (job.record == record) {
            layers.push_back(job.layer);
        }
    }
    return layers;
}

auto angle_between(
    vec3f a, vec3f b
) -> float32 {
    return std::acos(std::clamp(math::dot(a, b), -1.0F, 1.0F));
}

}  // namespace

TEST_CASE(
    "octahedral texels round trip through directions", "[lights][shadows]"
) {
    constexpr int32 side = 64;
    for (int32 y = 0; y < side; ++y) {
        for (int32 x = 0; x < side; ++x) {
            const vec3f direction = gfx::shadow_texel_direction(side, {x, y});
            CHECK(math::length(direction) == Approx(1.0F));
            CHECK(gfx::shadow_texel_of(side, direction) == vec2i{x, y});
        }
    }

    for (const vec3f direction :
         {vec3f{0.0F, 0.0F, 1.0F},
          vec3f{0.0F, 0.0F, -1.0F},
          math::normalize(vec3f{1.0F, -2.0F, -3.0F})}) {
        const vec3f back = gfx::octahedral_decode(gfx::octahedral_encode(direction));
        CHECK(angle_between(back, direction) < 1.0e-3F);
    }
}

TEST_CASE(
    "a texel past the tile edge wraps to its neighbour on the sphere", "[lights][shadows]"
) {
    constexpr int32 side      = 64;
    const float32 texel_angle = 3.545F / static_cast<float32>(side);
    const std::array<vec2i, 4> steps{vec2i{1, 0}, vec2i{-1, 0}, vec2i{0, 1}, vec2i{0, -1}};

    for (int32 along = 0; along < side; ++along) {
        for (const vec2i edge :
             {vec2i{0, along}, vec2i{side - 1, along}, vec2i{along, 0}, vec2i{along, side - 1}}) {
            for (const vec2i step : steps) {
                const vec2i beyond = edge + step;
                const bool outside =
                    beyond.x < 0 || beyond.y < 0 || beyond.x >= side || beyond.y >= side;
                if (!outside) {
                    continue;
                }
                const vec2i wrapped = gfx::shadow_wrap_texel(side, beyond);
                const float32 apart = angle_between(
                    gfx::shadow_texel_direction(side, edge),
                    gfx::shadow_texel_direction(side, wrapped)
                );
                CHECK(apart < 3.0F * texel_angle);
            }
        }
    }
}

TEST_CASE(
    "the allocator splits and merges tiles", "[lights][shadows]"
) {
    gfx::shadow_tile_allocator tiles;
    const uint32 whole = tiles.free_cells();
    CHECK(whole == static_cast<uint32>(gfx::shadow_cells_x * gfx::shadow_cells_y));

    std::vector<gfx::shadow_place> taken;
    std::set<std::pair<int32, int32>> cells;
    for (uint32 size_class = 0; size_class < gfx::shadow_size_classes; ++size_class) {
        for (int32 count = 0; count < 5; ++count) {
            const auto place = tiles.take(size_class);
            REQUIRE(place.has_value());
            const int32 span = 1 << size_class;
            CHECK(place->x % span == 0);
            CHECK(place->y % span == 0);
            for (int32 y = place->y; y < place->y + span; ++y) {
                for (int32 x = place->x; x < place->x + span; ++x) {
                    CHECK(cells.insert({x, y}).second);
                }
            }
            taken.push_back(*place);
        }
    }
    CHECK(tiles.free_cells() == whole - static_cast<uint32>(cells.size()));

    for (const gfx::shadow_place place : taken) {
        tiles.give_back(place);
    }
    CHECK(tiles.free_cells() == whole);

    uint32 largest = 0;
    while (tiles.take(gfx::shadow_size_classes - 1).has_value()) {
        ++largest;
    }
    CHECK(largest == whole / 64);
    CHECK_FALSE(tiles.take(0).has_value());
}

TEST_CASE(
    "a nearer light takes a larger tile and keeps it across a small move", "[lights][shadows]"
) {
    const gfx::shadow_settings settings;
    CHECK(gfx::shadow_class_for(10.0F, std::nullopt, settings) == 3);
    CHECK(gfx::shadow_class_for(30.0F, std::nullopt, settings) == 2);
    CHECK(gfx::shadow_class_for(100.0F, std::nullopt, settings) == 1);
    CHECK(gfx::shadow_class_for(300.0F, std::nullopt, settings) == 0);

    CHECK(gfx::shadow_class_for(26.0F, 3U, settings) == 3);
    CHECK(gfx::shadow_class_for(28.0F, 3U, settings) == 2);
    CHECK(gfx::shadow_class_for(22.0F, 2U, settings) == 2);
    CHECK(gfx::shadow_class_for(20.0F, 2U, settings) == 3);
}

TEST_CASE(
    "near lights push far ones out of a full atlas", "[lights][shadows]"
) {
    gfx::shadow_settings settings;
    settings.texel_budget = 1U << 30U;

    std::vector<gfx::gpu_light_source> records;
    for (int32 index = 0; index < 512; ++index) {
        records.push_back(light_at({30.0F, 0.0F, static_cast<float32>(index) * 0.01F}));
    }

    gfx::shadow_tile_planner planner;
    planner.plan(records, {}, {}, {}, settings);
    CHECK(planner.get_stats().placed == 512);
    CHECK(planner.get_stats().by_class[2] == 512);
    CHECK(planner.get_stats().free_cells == 0);

    for (int32 index = 0; index < 128; ++index) {
        records.push_back(light_at({5.0F, static_cast<float32>(index) * 0.01F, 0.0F}));
    }
    planner.plan(records, {}, {}, {}, settings);

    CHECK(planner.get_stats().by_class[3] == 128);
    CHECK(planner.get_stats().placed == 128);
    CHECK(planner.get_stats().evicted == 512);
    for (uint32 index = 512; index < records.size(); ++index) {
        REQUIRE(planner.place_of(index).has_value());
        CHECK(planner.place_of(index)->size_class == 3);
    }
}

TEST_CASE(
    "world and object layers go stale on their own", "[lights][shadows]"
) {
    gfx::shadow_settings settings;
    const std::vector records{light_at({0.0F, 0.0F, 0.0F}), light_at({500.0F, 0.0F, 0.0F})};

    gfx::shadow_tile_planner planner;
    planner.plan(records, {}, {}, {}, settings);
    CHECK(layers_of(planner, 0) == std::vector<uint32>{gfx::shadow_layer::world});
    CHECK(layers_of(planner, 1).empty());
    CHECK(planner.tiles()[0].flags == gfx::shadow_tile_flag::world);
    CHECK(planner.tiles()[0].range == Approx(10.0F));
    CHECK(planner.tiles()[1].range == 0.0F);

    planner.plan(records, {}, {}, {}, settings);
    CHECK(planner.jobs().empty());

    const std::vector far_edit{
        gfx::shadow_box{.low = {40.0F, 0.0F, 0.0F}, .high = {41.0F, 1.0F, 1.0F}}
    };
    planner.plan(records, {}, far_edit, {}, settings);
    CHECK(planner.jobs().empty());

    const std::vector near_edit{
        gfx::shadow_box{.low = {3.0F, 0.0F, 0.0F}, .high = {4.0F, 1.0F, 1.0F}}
    };
    planner.plan(records, {}, near_edit, {}, settings);
    CHECK(layers_of(planner, 0) == std::vector<uint32>{gfx::shadow_layer::world});

    std::vector body{
        gfx::shadow_object{.low = {2.0F, 0.0F, 0.0F}, .high = {3.0F, 2.0F, 1.0F}, .pose = 7}
    };
    planner.plan(records, {}, {}, body, settings);
    CHECK(layers_of(planner, 0) == std::vector<uint32>{gfx::shadow_layer::objects});
    CHECK(
        planner.tiles()[0].flags == (gfx::shadow_tile_flag::world | gfx::shadow_tile_flag::objects)
    );

    planner.plan(records, {}, {}, body, settings);
    CHECK(planner.jobs().empty());

    body[0].pose = 8;
    planner.plan(records, {}, {}, body, settings);
    CHECK(layers_of(planner, 0) == std::vector<uint32>{gfx::shadow_layer::objects});

    planner.plan(records, {}, {}, {}, settings);
    CHECK(planner.jobs().empty());
    CHECK(planner.tiles()[0].flags == gfx::shadow_tile_flag::world);

    std::vector moved = records;
    moved[0]          = light_at({1.0F, 0.0F, 0.0F});
    planner.plan(moved, {}, {}, body, settings);
    CHECK(
        layers_of(planner, 0) ==
        std::vector<uint32>{gfx::shadow_layer::world, gfx::shadow_layer::objects}
    );
    CHECK(planner.tiles()[0].origin == vec3f{1.0F, 0.0F, 0.0F});
}

TEST_CASE(
    "the texel budget spreads fresh tiles over frames", "[lights][shadows]"
) {
    gfx::shadow_settings settings;
    settings.texel_budget = 3U * 512U * 512U;

    std::vector<gfx::gpu_light_source> records;
    for (int32 index = 0; index < 10; ++index) {
        records.push_back(light_at({static_cast<float32>(index), 0.0F, 0.0F}));
    }

    gfx::shadow_tile_planner planner;
    uint32 frames = 0;
    uint32 traced = 0;
    do {
        planner.plan(records, {}, {}, {}, settings);
        CHECK(planner.get_stats().texels_traced <= settings.texel_budget);
        traced += planner.get_stats().world_jobs;
        ++frames;
    } while (planner.get_stats().waiting > 0 && frames < 10);

    CHECK(traced == 10);
    CHECK(frames == 4);
    for (const gfx::gpu_shadow_tile& tile : planner.tiles()) {
        CHECK(tile.flags == gfx::shadow_tile_flag::world);
    }
}
