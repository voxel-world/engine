#include <catch2/catch_test_macros.hpp>

import std;

import vw.core;
import vw.world.content;
import vw.world;

using namespace vw;
using namespace vw::ecs;

namespace {

constexpr int32 side = 64;

auto ground_chunk(
    world& w
) -> std::shared_ptr<vw::content::chunk_volume> {
    auto model = vw::content::model_draft::create({side, side, side});
    for (int32 z = 0; z < side; ++z) {
        for (int32 x = 0; x < side; ++x) {
            model->set_voxel({x, 0, z}, color_ids::brown[4]).value();
        }
    }
    return std::make_shared<vw::content::chunk_volume>(
        w.system<vw::ecs::model_system>().publish_static(std::move(*model)).value()
    );
}

}  // namespace

TEST_CASE(
    "the grid names every chunk whose voxels came, went or changed", "[world][grid]"
) {
    world w;
    world_grid grid{w};

    const uint64 start = grid.occupancy_serial();

    static_cast<void>(grid.place_chunk({0, 0, 0}, ground_chunk(w)));
    static_cast<void>(grid.place_chunk({1, 0, 0}, ground_chunk(w)));
    grid.register_column({0, 0}, {0});
    grid.register_column({1, 0}, {0});

    const auto placed = grid.occupancy_changes_since(start);
    REQUIRE(placed);
    REQUIRE(placed->size() == 4);
    CHECK((*placed)[0] == occupancy_change{.chunk = {0, 0, 0}});
    CHECK((*placed)[1] == occupancy_change{.chunk = {1, 0, 0}});
    CHECK((*placed)[2] == occupancy_change{.chunk = {0, 0, 0}, .whole_column = true});
    CHECK((*placed)[3] == occupancy_change{.chunk = {1, 0, 0}, .whole_column = true});

    const uint64 settled = grid.occupancy_serial();
    REQUIRE(grid.occupancy_changes_since(settled)->empty());

    const int32 units = grid.world_units_per_voxel();
    grid.set_voxel({5 * units, 3 * units, 5 * units}, color_ids::gray[8]);
    grid.unload_column({1, 0});

    const auto later = grid.occupancy_changes_since(settled);
    REQUIRE(later);
    REQUIRE(later->size() == 3);
    CHECK(
        (*later)[0] ==
        occupancy_change{.chunk = {0, 0, 0}, .position = {5, 3, 5}, .whole_chunk = false}
    );
    CHECK((*later)[1] == occupancy_change{.chunk = {1, 0, 0}});
    CHECK((*later)[2] == occupancy_change{.chunk = {1, 0, 0}, .whole_column = true});
}

TEST_CASE(
    "a reader that fell too far behind is told to start over", "[world][grid]"
) {
    world w;
    world_grid grid{w};

    static_cast<void>(grid.place_chunk({0, 0, 0}, ground_chunk(w)));
    grid.register_column({0, 0}, {0});

    const uint64 start = grid.occupancy_serial();
    for (int32 i = 0; i < 9000; ++i) {
        grid.set_voxel({5, 3, 5}, (i % 2) == 0 ? color_ids::gray[8] : color_ids::air);
    }

    CHECK_FALSE(grid.occupancy_changes_since(start));
    CHECK(grid.occupancy_changes_since(grid.occupancy_serial()));
}

TEST_CASE(
    "serials of two grids never answer for each other", "[world][grid]"
) {
    world w;
    world_grid first{w};
    world_grid second{w};

    static_cast<void>(first.place_chunk({0, 0, 0}, ground_chunk(w)));

    CHECK_FALSE(second.occupancy_changes_since(first.occupancy_serial()));
    CHECK_FALSE(first.occupancy_changes_since(second.occupancy_serial()));
}

TEST_CASE(
    "a state change reaches the chunk's model and leaves occupancy alone", "[world][grid][state]"
) {
    world w;
    world_grid grid{w};

    static_cast<void>(grid.place_chunk({0, 0, 0}, ground_chunk(w)));
    grid.register_column({0, 0}, {0});

    const int32 units    = grid.world_units_per_voxel();
    const vec3i ground   = {5 * units, 0, 5 * units};
    const vec3i air      = {5 * units, 9 * units, 5 * units};
    const auto& voxels   = grid.find_chunk({0, 0, 0})->get_model();
    const uint64 settled = grid.occupancy_serial();
    const auto before    = voxels.read()->revision();

    grid.set_state(ground, voxel_state{9});

    REQUIRE(grid.get_state(ground) == voxel_state{9});
    REQUIRE(voxels.read()->revision() != before);
    REQUIRE(grid.occupancy_serial() == settled);
    REQUIRE(grid.occupancy_changes_since(settled)->empty());

    const auto marked = voxels.read()->revision();
    grid.set_state(ground, voxel_state{9});
    grid.set_state(air, voxel_state{9});

    REQUIRE(voxels.read()->revision() == marked);
    REQUIRE(grid.get_state(air) == voxel_state{});
    REQUIRE(grid.get_state({900 * units, 0, 0}) == voxel_state{});
}

// см. docs/architecture/world.md#мировая-сетка
TEST_CASE(
    "a box fill writes across chunks, skips what is absent and names each chunk once",
    "[world][grid]"
) {
    world w;
    world_grid grid{w};
    static_cast<void>(grid.place_chunk({0, 0, 0}, ground_chunk(w)));
    static_cast<void>(grid.place_chunk({1, 0, 0}, ground_chunk(w)));
    grid.register_column({0, 0}, {0});
    grid.register_column({1, 0}, {0});
    const int32 units    = grid.world_units_per_voxel();
    const uint64 settled = grid.occupancy_serial();
    const auto at        = [&](int32 x, int32 y, int32 z) {
        return grid.get_color({x * units, y * units, z * units});
    };

    REQUIRE(grid.fill_voxels({60, 2, 4}, {67, 3, 5}, color_ids::gray[8]) == 8 * 2 * 2);
    CHECK(at(60, 2, 4) == color_ids::gray[8]);
    CHECK(at(67, 3, 5) == color_ids::gray[8]);
    CHECK(at(59, 2, 4).is_empty());
    CHECK(at(68, 3, 5).is_empty());

    const auto noted = grid.occupancy_changes_since(settled);
    REQUIRE(noted);
    REQUIRE(noted->size() == 2);
    CHECK((*noted)[0] == occupancy_change{.chunk = {0, 0, 0}});
    CHECK((*noted)[1] == occupancy_change{.chunk = {1, 0, 0}});

    REQUIRE(grid.fill_voxels({60, 2, 4}, {67, 3, 5}, color_ids::gray[8]) == 0);

    const auto shape_of = [&](vec3i chunk) {
        return grid.find_chunk(chunk)->get_model().read()->revision();
    };
    const auto requested = [&] {
        return std::ranges::contains(
            w.registry().requested<model_component>(), grid.find_chunk({1, 0, 0})->get_entity()
        );
    };
    const auto beside = shape_of({1, 0, 0});
    w.registry().clear_requested<model_component>();
    REQUIRE(grid.fill_voxels({63, 5, 9}, {63, 5, 9}, color_ids::gray[8]) == 1);
    CHECK(shape_of({1, 0, 0}) == beside);
    CHECK(requested());
    const auto again = shape_of({1, 0, 0});
    w.registry().clear_requested<model_component>();
    grid.set_voxel({63 * units, 6 * units, 9 * units}, color_ids::gray[8]);
    CHECK(shape_of({1, 0, 0}) == again);
    CHECK(requested());
    const auto inner = shape_of({1, 0, 0});
    w.registry().clear_requested<model_component>();
    grid.set_voxel({30 * units, 6 * units, 9 * units}, color_ids::gray[8]);
    CHECK(shape_of({1, 0, 0}) == inner);
    CHECK_FALSE(requested());
    REQUIRE(grid.fill_voxels({60, 0, 4}, {61, 2, 4}, color_ids::gray[4], true) == 2);
    CHECK(at(60, 1, 4) == color_ids::gray[4]);
    CHECK(at(60, 2, 4) == color_ids::gray[8]);
    CHECK(at(60, 0, 4) == color_ids::brown[4]);
    REQUIRE(grid.fill_voxels({60, 2, 4}, {61, 2, 4}, color_ids::air) == 2);
    CHECK(at(60, 2, 4).is_empty());
    REQUIRE(grid.fill_voxels({0, 70, 0}, {3, 72, 3}, color_ids::gray[8]) == 0);
    REQUIRE(grid.fill_voxels({200, 0, 0}, {203, 2, 3}, color_ids::gray[8]) == 0);
}

// см. docs/architecture/world.md#мировая-сетка
TEST_CASE(
    "a box fill takes the cover off what it buries and what it digs out", "[world][grid]"
) {
    world w;
    world_grid grid{w};
    static_cast<void>(grid.place_chunk({0, 0, 0}, ground_chunk(w)));
    static_cast<void>(grid.place_chunk({0, 1, 0}, ground_chunk(w)));
    grid.register_column({0, 0}, {0, 1});
    const int32 units = grid.world_units_per_voxel();
    grid.set_voxel(vec3i{40, 63, 40} * units, color_ids::brown[4]);
    grid.set_voxel(vec3i{40, 64, 40} * units, color_ids::air);
    REQUIRE(grid.plant_cover({10, 1, 10}, 1));
    REQUIRE(grid.plant_cover({20, 1, 20}, 1));
    REQUIRE(grid.plant_cover({30, 1, 30}, 1));
    REQUIRE(grid.plant_cover({40, 64, 40}, 1));
    REQUIRE(grid.plant_cover({50, 65, 50}, 1));

    REQUIRE(grid.fill_voxels({10, 1, 10}, {10, 1, 10}, color_ids::gray[8]) == 1);
    CHECK(grid.cover_at({10, 1, 10}) == 0);
    CHECK(grid.cover_at({20, 1, 20}) == 1);

    REQUIRE(grid.fill_voxels({30, 0, 30}, {30, 0, 30}, color_ids::air) == 1);
    CHECK(grid.cover_at({30, 1, 30}) == 0);

    REQUIRE(grid.fill_voxels({40, 64, 40}, {40, 64, 40}, color_ids::air) == 0);
    CHECK(grid.cover_at({40, 64, 40}) == 1);
    REQUIRE(grid.fill_voxels({40, 64, 40}, {40, 64, 40}, color_ids::gray[8]) == 1);
    CHECK(grid.cover_at({40, 64, 40}) == 0);

    CHECK(grid.cover_at({50, 65, 50}) == 1);
    CHECK(grid.cover_at({20, 1, 20}) == 1);

    REQUIRE(grid.fill_voxels({20, 0, 20}, {20, 0, 20}, color_ids::gray[8]) == 1);
    CHECK(grid.cover_at({20, 1, 20}) == 0);
}

// см. docs/architecture/world.md#мировая-сетка
TEST_CASE(
    "how long a box fill takes over rough ground", "[.fill_measure]"
) {
    world w;
    world_grid grid{w};
    const auto rough = [&] {
        auto model = vw::content::model_draft::create({side, side, side});
        for (int32 z = 0; z < side; ++z) {
            for (int32 x = 0; x < side; ++x) {
                const int32 top = 20 + ((x * 7 + z * 13) % 9);
                for (int32 y = 0; y <= top; ++y) {
                    model
                        ->set_voxel(
                            {x, y, z},
                            (x + y + z) % 3 == 0 ? color_ids::brown[4] : color_ids::gray[6]
                        )
                        .value();
                }
            }
        }
        return std::make_shared<vw::content::chunk_volume>(
            w.system<vw::ecs::model_system>().publish_static(std::move(*model)).value()
        );
    };
    for (int32 cz = -1; cz <= 1; ++cz) {
        for (int32 cx = -1; cx <= 1; ++cx) {
            static_cast<void>(grid.place_chunk({cx, 0, cz}, rough()));
            grid.register_column({cx, cz}, {0});
        }
    }

    const auto timed = [](auto&& work) {
        const auto began = std::chrono::steady_clock::now();
        work();
        return std::chrono::duration<float64, std::milli>(std::chrono::steady_clock::now() - began)
            .count();
    };

    uint32 cleared = 0;
    const float64 clear_ms =
        timed([&] { cleared = grid.fill_voxels({0, 16, 0}, {31, 39, 31}, color_ids::air); });
    uint32 idle = 0;
    const float64 idle_ms =
        timed([&] { idle = grid.fill_voxels({0, 16, 0}, {31, 39, 31}, color_ids::air); });
    uint32 floored = 0;
    const float64 floor_ms =
        timed([&] { floored = grid.fill_voxels({0, 15, 0}, {31, 15, 31}, color_ids::gray[8]); });
    const float64 refresh_ms = timed([&] { grid.refresh_chunk({0, 0, 0}); });
    uint32 seam              = 0;
    const float64 seam_ms =
        timed([&] { seam = grid.fill_voxels({56, 16, 0}, {71, 39, 31}, color_ids::air); });

    std::println(
        std::cerr,
        "clear {} voxels {:.2f} ms; same again {} voxels {:.2f} ms; floor {} voxels {:.2f} ms; "
        "refresh one chunk {:.2f} ms; across a seam {} voxels {:.2f} ms",
        cleared,
        clear_ms,
        idle,
        idle_ms,
        floored,
        floor_ms,
        refresh_ms,
        seam,
        seam_ms
    );
    REQUIRE(cleared > 0);
}

// см. docs/architecture/world.md#мировая-сетка
TEST_CASE(
    "after edits and fills every seam slice is what a full refresh would take", "[world][grid]"
) {
    world w;
    world_grid grid{w};
    const int32 units = grid.world_units_per_voxel();
    std::vector<vec3i> coords;
    for (int32 cy = 0; cy < 2; ++cy) {
        for (int32 cz = 0; cz < 2; ++cz) {
            for (int32 cx = 0; cx < 3; ++cx) {
                static_cast<void>(grid.place_chunk({cx, cy, cz}, ground_chunk(w)));
                coords.push_back({cx, cy, cz});
            }
        }
    }
    for (int32 cz = 0; cz < 2; ++cz) {
        for (int32 cx = 0; cx < 3; ++cx) {
            grid.register_column({cx, cz}, {0, 1});
        }
    }
    for (const vec3i& coord : coords) {
        grid.refresh_chunk(coord);
    }

    std::mt19937 dice{17U};
    std::uniform_int_distribution<int32> edge{0, 3};
    std::uniform_int_distribution<int32> anywhere{0, side - 1};
    std::uniform_int_distribution<int32> chunk_x{0, 2};
    std::uniform_int_distribution<int32> chunk_yz{0, 1};
    std::uniform_int_distribution<int32> axis{0, 2};
    const std::array<int32, 4> near_border{0, 1, side - 2, side - 1};
    for (int32 round = 0; round < 400; ++round) {
        vec3i local{anywhere(dice), anywhere(dice), anywhere(dice)};
        local[axis(dice)] = near_border[static_cast<std::size_t>(edge(dice))];
        const vec3i cell  = vec3i{chunk_x(dice), chunk_yz(dice), chunk_yz(dice)} * side + local;
        grid.set_voxel(cell * units, round % 3 == 0 ? voxel{} : voxel{color_ids::gray[8]});
    }
    static_cast<void>(grid.fill_voxels({60, 10, 20}, {70, 70, 40}, color_ids::green[4]));
    static_cast<void>(grid.fill_voxels({100, 60, 60}, {140, 66, 70}, color_ids::air));

    for (const vec3i& coord : coords) {
        const auto& volume = *grid.find_chunk(coord)->get_volume();
        std::vector<std::array<uint64, side>> kept;
        for (const spatial::cube::face face : spatial::cube::faces) {
            kept.push_back(
                volume.has_boundary_slice(face) ?
                    volume.get_boundary_face(face).rows :
                    std::array<uint64, side>{}
            );
        }
        grid.refresh_chunk(coord);
        std::size_t index = 0;
        for (const spatial::cube::face face : spatial::cube::faces) {
            const auto fresh = volume.has_boundary_slice(face) ?
                volume.get_boundary_face(face).rows :
                std::array<uint64, side>{};
            INFO(
                "chunk " << coord.x << " " << coord.y << " " << coord.z << " face "
                         << static_cast<int32>(face)
            );
            CHECK(kept[index] == fresh);
            ++index;
        }
    }
}
