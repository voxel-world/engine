#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

import std;

import vw.core;
import vw.asset;
import vw.physics;
import vw.ecs;
import vw.world;

using namespace vw;
using namespace vw::ecs;

namespace {

constexpr int32 side = 64;

auto ground_chunk(
    world& w
) -> std::shared_ptr<asset::chunk_volume> {
    auto model = w.resource<asset::model_registry>().create_unnamed(side, side, side);
    for (int32 z = 0; z < side; ++z) {
        for (int32 x = 0; x < side; ++x) {
            model->set_voxel(x, 0, z, voxels::brown[4]);
        }
    }
    return std::make_shared<asset::chunk_volume>(model);
}

}  // namespace

TEST_CASE(
    "world reads distinguish an absent column from known air without a model",
    "[world][grid][physics]"
) {
    world w;
    world_grid grid{w};
    const world_read_context context{grid};
    const grid_voxels field{grid};
    const vec3i coord{-2, 5, 3};
    const vec3i cell = coord * side;
    const physics::cell_box region{.low = cell, .high = cell};
    std::array<uint8, 1> occupied{};
    CHECK(context.read(coord).kind == world_chunk_kind::unknown);
    CHECK_FALSE(field.read(region, occupied));
    CHECK(field.cube_at(cell).kind != physics::cell_kind::open);
    const uint64 before = field.revision();

    grid.register_column({coord.x, coord.z}, {});

    CHECK(grid.chunk_count() == 0);
    CHECK(context.read(coord).kind == world_chunk_kind::air);
    CHECK(context.read(coord).held == nullptr);
    CHECK_FALSE(context.read(coord).voxels.valid());
    REQUIRE(field.read(region, occupied));
    CHECK(occupied[0] == 0);
    CHECK(field.cube_at(cell).kind == physics::cell_kind::open);
    CHECK(field.changed_since(before, region));
    const uint64 loaded = field.revision();

    grid.unload_column({coord.x, coord.z});

    CHECK(context.read(coord).kind == world_chunk_kind::unknown);
    CHECK_FALSE(field.read(region, occupied));
    CHECK(field.cube_at(cell).kind != physics::cell_kind::open);
    CHECK(field.changed_since(loaded, region));
    const uint64 unloaded = field.revision();
    grid.register_column({coord.x + 1, coord.z}, {});
    grid.unload_column({coord.x + 1, coord.z});
    CHECK_FALSE(field.changed_since(unloaded, region));
}

TEST_CASE(
    "retained world readers see committed roots and same coordinate chunk reuse",
    "[world][grid][physics]"
) {
    world w;
    world_grid grid{w};
    static_cast<void>(grid.place_chunk({0, 0, 0}, ground_chunk(w)));
    grid.register_column({0, 0}, {0});
    const world_read_context context{grid};
    const grid_voxels field{grid};
    const vec3i cell{3, 4, 5};
    const vec3i at = cell * grid.world_units_per_voxel();
    REQUIRE(context.read({0, 0, 0}).kind == world_chunk_kind::data);
    CHECK_FALSE(field.solid_at(cell));

    grid.set_voxel(at, voxels::gray[8]);

    CHECK(field.solid_at(cell));
    CHECK(field.probe(cell).solid);
    CHECK(context.read({0, 0, 0}).voxels.get_voxel(cell) == voxels::gray[8]);
    const uint64 occupied_revision = field.revision();
    grid.set_state(at, voxel_state{9});
    CHECK(field.revision() == occupied_revision);
    CHECK(context.read({0, 0, 0}).voxels.get_state(cell) == voxel_state{9});

    grid.unload_column({0, 0});

    CHECK_FALSE(field.solid_at(cell));
    CHECK(context.read({0, 0, 0}).kind == world_chunk_kind::unknown);
    static_cast<void>(grid.place_chunk({0, 0, 0}, ground_chunk(w)));
    grid.register_column({0, 0}, {0});
    CHECK_FALSE(field.solid_at(cell));
    CHECK_FALSE(field.probe(cell).solid);
    CHECK(context.read({0, 0, 0}).voxels.get_voxel(cell).is_empty());
    CHECK(field.solid_at({3, 0, 5}));
}

// см. docs/architecture/physics.md#физика
TEST_CASE(
    "physics reads the grid's voxels as the grid holds them", "[world][physics]"
) {
    world w;
    world_grid grid{w};
    static_cast<void>(grid.place_chunk({0, 0, 0}, ground_chunk(w)));
    static_cast<void>(grid.place_chunk({1, 0, 0}, ground_chunk(w)));
    grid.register_column({0, 0}, {0});
    grid.register_column({1, 0}, {0});
    const int32 units = grid.world_units_per_voxel();
    grid.set_voxel({side * units, 2 * units, 3 * units}, voxels::gray[8]);

    const grid_voxels field{grid};
    CHECK(field.cell_units() == static_cast<float32>(units));

    physics::voxel_block block;
    REQUIRE(block.load(field, {.low = {side - 2, 0, 0}, .high = {side + 1, 3, 4}}));
    for (int32 y = 0; y <= 3; ++y) {
        for (int32 z = 0; z <= 4; ++z) {
            for (int32 x = side - 2; x <= side + 1; ++x) {
                INFO(x << " " << y << " " << z);
                CHECK(
                    block.is_solid({x, y, z}) ==
                    !grid.get_voxel({x * units, y * units, z * units}).is_empty()
                );
                CHECK(field.solid_at({x, y, z}) == block.is_solid({x, y, z}));
            }
        }
    }
    CHECK(block.is_solid({side, 2, 3}));
    CHECK(block.is_solid({side - 1, 0, 0}));
    CHECK_FALSE(block.is_solid({side - 1, 1, 0}));

    CHECK_FALSE(block.load(field, {.low = {side * 2 - 1, 0, 0}, .high = {side * 2, 0, 0}}));
    CHECK_FALSE(field.solid_at({side * 2, 0, 0}));
}

// см. docs/architecture/physics.md#физика
TEST_CASE(
    "the grid tells physics whether cells near a body changed since a revision", "[world][physics]"
) {
    world w;
    world_grid grid{w};
    static_cast<void>(grid.place_chunk({0, 0, 0}, ground_chunk(w)));
    static_cast<void>(grid.place_chunk({1, 0, 0}, ground_chunk(w)));
    grid.register_column({0, 0}, {0});
    grid.register_column({1, 0}, {0});
    const int32 units = grid.world_units_per_voxel();
    const grid_voxels field{grid};
    const physics::cell_box near{.low = {2, 0, 2}, .high = {6, 4, 6}};
    const physics::cell_box beside{.low = {side + 2, 0, 2}, .high = {side + 6, 4, 6}};

    const uint64 seen = field.revision();
    CHECK_FALSE(field.changed_since(seen, near));
    grid.set_voxel({4 * units, 1 * units, 4 * units}, voxels::gray[8]);
    CHECK(field.changed_since(seen, near));
    CHECK_FALSE(field.changed_since(seen, beside));
    CHECK_FALSE(field.changed_since(field.revision(), near));

    const uint64 before_load = field.revision();
    static_cast<void>(grid.place_chunk({0, 3, 0}, ground_chunk(w)));
    CHECK_FALSE(field.changed_since(before_load, near));
    CHECK(
        field.changed_since(before_load, {.low = {2, 3 * side, 2}, .high = {6, (3 * side) + 4, 6}})
    );
    CHECK_FALSE(field.changed_since(before_load, beside));
}

namespace {

struct generated_land final {
    world w;
    asset::model_identity_pool identities;
    asset::page_pool pages;
    perlin_terrain_generator generator{identities, pages, perlin_terrain_generator::params{}};
    world_grid grid{w, perlin_terrain_generator::params{}.world_units_per_voxel};

    generated_land() {
        for (int32 cx = -1; cx <= 0; ++cx) {
            for (int32 cz = -1; cz <= 0; ++cz) {
                gen_column column{cx, cz};
                terrain_context made{
                    .cx           = cx,
                    .cz           = cz,
                    .create_chunk = [&column](int32 y) -> chunk_data& {
                        return column.create_chunk(y, chunk_data{});
                    },
                };
                generator.generate(made);
                std::vector<int32> levels;
                for (auto& [y, data] : column.get_all_chunk_data()) {
                    static_cast<void>(grid.place_chunk(data.coord, std::move(data.volume)));
                    levels.push_back(y);
                }
                std::ranges::sort(levels);
                grid.register_column({cx, cz}, std::move(levels));
            }
        }
    }

    [[nodiscard]] auto solid(
        const vec3i& cell
    ) const -> bool {
        const int32 units = grid.world_units_per_voxel();
        return !grid.get_voxel(cell * units).is_empty();
    }

    [[nodiscard]] auto surface(
        int32 x, int32 z
    ) const -> int32 {
        return grid.get_surface_voxel_y(x, z).value_or(0);
    }
};

struct cell_by_cell final : physics::voxel_field {
    explicit cell_by_cell(
        const grid_voxels& field
    )
        : inner{&field} {}

    const grid_voxels* inner;

    [[nodiscard]] auto cell_units() const -> float32 override {
        return inner->cell_units();
    }

    [[nodiscard]] auto read(
        const physics::cell_box& region, std::span<uint8> solid
    ) const -> bool override {
        return inner->read(region, solid);
    }
};

}  // namespace

// см. docs/architecture/physics.md#физика
TEST_CASE(
    "a block read page by page holds what the grid holds, across chunk and page seams",
    "[world][physics]"
) {
    const generated_land land;
    const grid_voxels field{land.grid};
    std::mt19937 dice{3U};
    std::uniform_int_distribution<int32> across{-60, 50};
    std::uniform_int_distribution<int32> span{1, 20};
    physics::voxel_block block;
    for (int32 round = 0; round < 200; ++round) {
        const int32 x = across(dice);
        const int32 z = across(dice);
        const int32 y = land.surface(x, z) - 6;
        const physics::cell_box region{
            .low = {x, y, z}, .high = {x + span(dice), y + span(dice), z + span(dice)}
        };
        if (region.high.x >= 64 || region.high.z >= 64) {
            continue;
        }
        REQUIRE(block.load(field, region));
        for (int32 cy = region.low.y; cy <= region.high.y; ++cy) {
            for (int32 cz = region.low.z; cz <= region.high.z; ++cz) {
                for (int32 cx = region.low.x; cx <= region.high.x; ++cx) {
                    if (block.is_solid({cx, cy, cz}) != land.solid({cx, cy, cz})) {
                        FAIL("cell " << cx << " " << cy << " " << cz << " of round " << round);
                    }
                }
            }
        }
    }
    CHECK_FALSE(block.load(field, {.low = {60, 0, 0}, .high = {70, 1, 1}}));
}

// см. docs/architecture/physics.md#физика
TEST_CASE(
    "an open cube the grid reports holds no solid cell", "[world][physics]"
) {
    const generated_land land;
    const grid_voxels field{land.grid};
    std::mt19937 dice{5U};
    std::uniform_int_distribution<int32> across{-64, 63};
    std::uniform_int_distribution<int32> height{-40, 40};
    uint32 wide_cubes = 0;
    for (int32 round = 0; round < 3000; ++round) {
        const int32 x = across(dice);
        const int32 z = across(dice);
        const vec3i cell{x, land.surface(x, z) + height(dice), z};
        const physics::cell_cube cube = field.cube_at(cell);
        REQUIRE(cube.kind != physics::cell_kind::unloaded);
        CHECK((cube.kind == physics::cell_kind::solid) == land.solid(cell));
        if (cube.kind != physics::cell_kind::open || cube.side == 1) {
            continue;
        }
        ++wide_cubes;
        const vec3i low{cell.x & -cube.side, cell.y & -cube.side, cell.z & -cube.side};
        for (int32 cy = low.y; cy < low.y + cube.side; cy += cube.side == 64 ? 7 : 1) {
            for (int32 cz = low.z; cz < low.z + cube.side; cz += cube.side == 64 ? 5 : 1) {
                for (int32 cx = low.x; cx < low.x + cube.side; ++cx) {
                    if (land.solid({cx, cy, cz})) {
                        FAIL(
                            "cube of "
                            << cube.side << " at " << low.x << " " << low.y << " " << low.z
                        );
                    }
                }
            }
        }
    }
    CHECK(wide_cubes > 100);
    CHECK(field.cube_at({64, 0, 0}).kind == physics::cell_kind::unloaded);
}

// см. docs/architecture/physics.md#физика
TEST_CASE(
    "a ray leaping over open cubes meets what a ray going cell by cell meets", "[world][physics]"
) {
    const generated_land land;
    const grid_voxels field{land.grid};
    const cell_by_cell plain{field};
    const physics::space bodies;
    const float32 units = field.cell_units();
    std::mt19937 dice{9U};
    std::uniform_real_distribution<float32> across{-60.0f * units, 60.0f * units};
    std::uniform_real_distribution<float32> unit{0.0f, 1.0f};
    uint32 hits = 0;
    for (int32 round = 0; round < 3000; ++round) {
        const float32 x   = across(dice);
        const float32 z   = across(dice);
        const auto ground = static_cast<float32>(land.surface(
            static_cast<int32>(std::floor(x / units)), static_cast<int32>(std::floor(z / units))
        ));
        const vec3f from{x, (ground + 1.0f + 90.0f * unit(dice)) * units, z};
        const vec3f way{unit(dice) - 0.5f, unit(dice) - 0.8f, unit(dice) - 0.5f};
        const vec3f to     = from + math::normalize(way) * (units * (2.0f + 120.0f * unit(dice)));
        const auto leaping = bodies.cast_ray(&field, from, to, 0);
        const auto walking = bodies.cast_ray(&plain, from, to, 0);
        INFO("round " << round);
        REQUIRE(leaping.has_value() == walking.has_value());
        if (!leaping) {
            continue;
        }
        ++hits;
        CHECK(leaping->cell == walking->cell);
        CHECK(leaping->normal == walking->normal);
        CHECK(leaping->share == Catch::Approx(walking->share).margin(1.0e-4));
    }
    CHECK(hits > 500);
}

// см. docs/architecture/particles.md#система-воксельных-частиц
TEST_CASE(
    "a probe names an open cube only where no voxel and no fixture lies", "[world][physics]"
) {
    generated_land land;
    const grid_voxels field{land.grid};
    std::mt19937 dice{7U};
    std::uniform_int_distribution<int32> across{-64, 63};
    std::uniform_int_distribution<int32> height{-40, 40};
    uint32 wide_cubes = 0;
    for (int32 round = 0; round < 3000; ++round) {
        const int32 x = across(dice);
        const int32 z = across(dice);
        const vec3i cell{x, land.surface(x, z) + height(dice), z};
        const physics::cell_probe probe = field.probe(cell);
        CHECK(probe.solid == land.solid(cell));
        if (probe.open_side == 0) {
            CHECK(probe.solid);
            continue;
        }
        CHECK_FALSE(probe.solid);
        CHECK(std::has_single_bit(static_cast<uint32>(probe.open_side)));
        wide_cubes += probe.open_side > 1 ? 1U : 0U;
        const int32 reach = probe.open_side;
        const vec3i low{cell.x & -reach, cell.y & -reach, cell.z & -reach};
        for (int32 cy = low.y; cy < low.y + reach; cy += reach == 64 ? 7 : 1) {
            for (int32 cz = low.z; cz < low.z + reach; cz += reach == 64 ? 5 : 1) {
                for (int32 cx = low.x; cx < low.x + reach; ++cx) {
                    if (land.solid({cx, cy, cz})) {
                        FAIL(
                            "cube of " << reach << " at " << low.x << " " << low.y << " " << low.z
                        );
                    }
                }
            }
        }
    }
    CHECK(wide_cubes > 100);
    CHECK(field.probe({64, 0, 0}).open_side == chunk::size);

    vec3i sky{3, land.surface(3, 3) + 2, 3};
    while (field.probe(sky).open_side != asset::voxel_page_size) {
        ++sky.y;
        REQUIRE(sky.y < land.surface(3, 3) + 64);
    }
    chunk* holder = land.grid.get_chunk({0, sky.y >> 6, 0});
    REQUIRE(holder != nullptr);
    const float32 units = field.cell_units();
    const int32 floor   = land.surface(sky.x, sky.z) + 1;
    const float32 tall  = static_cast<float32>(sky.y - floor + 1) * units;
    const entity owner  = land.w.create().with<transform_component>().get_entity();
    land.w.edit<transform_component>(owner).set_position({
        (static_cast<float32>(sky.x) + 0.5F) * units,
        static_cast<float32>(floor) * units,
        (static_cast<float32>(sky.z) + 0.5F) * units,
    });
    land.w.modify(owner)
        .with(
            collider_component{{
                collider_box{
                    .name     = "body",
                    .position = {0.0F, tall * 0.5F, 0.0F},
                    .size     = {units * 0.5F, tall, units * 0.5F},
                    .layers   = spatial_layer::solid
                },
            }}
        )
        .with<fixture_component>();
    REQUIRE(land.grid.seat_fixture(owner));
    const grid_voxels after{land.grid};
    CHECK(after.probe(sky).fixture);
    CHECK_FALSE(after.probe(sky).solid);
    CHECK(after.probe(sky).open_side == 0);
    CHECK_FALSE(after.probe(sky + vec3i{1, 0, 0}).fixture);
    CHECK(after.probe(sky + vec3i{1, 0, 0}).open_side == 1);
}
