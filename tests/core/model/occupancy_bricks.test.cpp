#include <catch2/catch_test_macros.hpp>

import std;

import vw.core;

using namespace vw;

namespace {

constexpr int32 side = vw::content::voxel_occupancy::side;

}

TEST_CASE(
    "rows built page by page match the ones the mesher reads", "[occupancy]"
) {
    auto scattered_model = vw::content::model_draft::create({side, side, side});

    std::mt19937 rng{3};
    std::uniform_int_distribution<int32> place{0, side - 1};
    for (int32 i = 0; i < 4000; ++i) {
        scattered_model->set_voxel({place(rng), place(rng), place(rng)}, color_ids::gray[8])
            .value();
    }
    for (int32 z = 0; z < side; ++z) {
        for (int32 x = 0; x < side; ++x) {
            for (int32 y = 0; y < 12; ++y) {
                scattered_model->set_voxel({x, y, z}, color_ids::brown[4]).value();
            }
        }
    }
    static_cast<void>(scattered_model->compact_pages());

    const auto meshed = std::make_unique<vw::content::voxel_occupancy>();
    const auto paged  = std::make_unique<vw::content::voxel_occupancy>();
    paged->rows.fill(~uint64{0});

    REQUIRE(vw::content::build_occupancy(scattered_model->read(), *meshed));
    REQUIRE(vw::content::build_rows_page_by_page(scattered_model->read(), *paged));

    CHECK(meshed->rows == paged->rows);
}

TEST_CASE(
    "bit rows of a model of any size say which voxels are there", "[occupancy]"
) {
    for (const vec3i size :
         {vec3i{5, 9, 3}, vec3i{32, 16, 8}, vec3i{37, 21, 63}, vec3i{64, 4, 4}}) {
        auto figure = vw::content::model_draft::create({size.x, size.y, size.z});

        std::mt19937 rng{static_cast<uint32>(size.x * 31 + size.z)};
        std::bernoulli_distribution filled{0.35};
        for (int32 z = 0; z < size.z; ++z) {
            for (int32 y = 0; y < size.y; ++y) {
                for (int32 x = 0; x < size.x; ++x) {
                    if (filled(rng) || y == 0) {
                        figure->set_voxel({x, y, z}, color_ids::gray[8]).value();
                    }
                }
            }
        }
        static_cast<void>(figure->compact_pages());

        const uint32 row_words = vw::content::bit_row_words(size.x);
        std::vector<uint32> rows(
            static_cast<std::size_t>(row_words) * static_cast<std::size_t>(size.y * size.z),
            ~uint32{0}
        );
        vw::content::build_bit_rows(figure->read(), rows);

        for (int32 z = 0; z < size.z; ++z) {
            for (int32 y = 0; y < size.y; ++y) {
                const auto row = static_cast<std::size_t>(y + (size.y * z)) * row_words;
                for (int32 x = 0; x < static_cast<int32>(row_words) * 32; ++x) {
                    const bool bit =
                        ((rows[row + static_cast<std::size_t>(x >> 5)] >> (x & 31)) & 1U) != 0;
                    const bool there = x < size.x && !figure->read().voxel_at({x, y, z}).is_empty();

                    REQUIRE(bit == there);
                }
            }
        }
    }
}

TEST_CASE(
    "cost of reading and packing one chunk of hills", "[.occupancy_cost]"
) {
    auto hills = vw::content::model_draft::create({side, side, side});

    for (int32 z = 0; z < side; ++z) {
        for (int32 x = 0; x < side; ++x) {
            const float32 wave = std::sin(static_cast<float32>(x) * 0.13F) +
                std::cos(static_cast<float32>(z) * 0.09F);
            const int32 top = 24 + static_cast<int32>(wave * 9.0F);
            for (int32 y = 0; y <= top; ++y) {
                hills->set_voxel({x, y, z}, y == top ? color_ids::green[4] : color_ids::brown[4])
                    .value();
            }
        }
    }
    static_cast<void>(hills->compact_pages());

    const auto solid = std::make_unique<vw::content::voxel_occupancy>();
    std::vector<uint8> bricks(vw::content::occupancy_brick_count(0));

    constexpr int32 rounds = 2000;
    uint64 sink            = 0;

    const auto timed = [&](std::string_view what, auto&& work) {
        const auto started = std::chrono::steady_clock::now();
        for (int32 round = 0; round < rounds; ++round) {
            work();
        }
        const std::chrono::duration<float64, std::micro> spent =
            std::chrono::steady_clock::now() - started;
        std::println("{:<28} {:8.2f} us", what, spent.count() / rounds);
    };

    timed("build_occupancy", [&] {
        static_cast<void>(vw::content::build_occupancy(hills->read(), *solid));
        sink += solid->rows[100];
    });
    timed("build_x_rows", [&] {
        static_cast<void>(vw::content::build_x_rows(hills->read(), *solid));
        sink += solid->rows[100];
    });
    timed("build_rows_page_by_page", [&] {
        static_cast<void>(vw::content::build_rows_page_by_page(hills->read(), *solid));
        sink += solid->rows[100];
    });
    for (int32 level = 0; level < 3; ++level) {
        const std::span<uint8> out{bricks.data(), vw::content::occupancy_brick_count(level)};
        timed(std::format("pack level {}", level), [&] {
            vw::content::pack_occupancy_bricks(*solid, level, out);
            sink += out[7];
        });
    }

    CHECK(sink != 0);
}

TEST_CASE(
    "packing refuses a span that is not one chunk of bricks", "[occupancy]"
) {
    const auto solid = std::make_unique<vw::content::voxel_occupancy>();
    std::vector<uint8> bricks(100);

    REQUIRE_THROWS_AS(vw::content::pack_occupancy_bricks(*solid, 0, bricks), std::invalid_argument);
}
