#include <catch2/catch_test_macros.hpp>

import std;

import vw.core;
import vw.asset;
import vw.ecs;
import vw.physics;
import vw.world;

using namespace vw;
using namespace vw::ecs;

namespace {

constexpr int32 side   = 64;
constexpr int32 ground = 10;
constexpr int32 units  = 8;

class yard {
public:
    yard() {
        auto made = std::make_unique<world_grid>(world, units);
        grid_     = made.get();
        world.system<world_grid_system>().set_grid(std::move(made));
        load({0, 0});
    }

    auto load(vec2i column) -> void {
        auto model = world.resource<asset::model_registry>().create_unnamed(side, side, side);
        for (int32 y = 0; y <= ground; ++y) {
            for (int32 z = 0; z < side; ++z) {
                for (int32 x = 0; x < side; ++x) {
                    model->set_voxel(x, y, z, voxels::brown[4]);
                }
            }
        }
        static_cast<void>(grid_->place_chunk({column.x, 0, column.y}, std::make_shared<asset::chunk_volume>(model)));
        grid_->register_column(column, {0});
    }

    [[nodiscard]] auto grid() -> world_grid& {
        return *grid_;
    }

    [[nodiscard]] auto standing(float32 x, float32 z, const vec3f& size, layer_mask layers = spatial_layer::solid)
        -> entity {
        const auto made = world.create()
            .with<hierarchy_component>()
            .with<transform_component>()
            .with<spatial_component>()
            .get_entity();
        world.modify(made).with(collider_component{{
            collider_box{.name = "body", .position = {0.0F, size.y * 0.5F, 0.0F}, .size = size, .layers = layers},
        }});
        world.edit<ecs::spatial_component>(made).layer = spatial_layer::fixture;
        world.edit<ecs::transform_component>(made).set_position({x, floor_y, z});
        world.modify(made).with<fixture_component>();
        return made;
    }

    [[nodiscard]] auto kind_at(vec3i at) -> occupant_kind {
        const auto here = grid_->cell_at(at);
        return here ? here->kind : occupant_kind::empty;
    }

    [[nodiscard]] auto fixture_cells(vec3i low, vec3i high) -> int32 {
        int32 count = 0;
        for (int32 y = low.y; y <= high.y; ++y) {
            for (int32 z = low.z; z <= high.z; ++z) {
                for (int32 x = low.x; x <= high.x; ++x) {
                    count += kind_at({x, y, z}) == occupant_kind::fixture ? 1 : 0;
                }
            }
        }
        return count;
    }

    [[nodiscard]] auto bodies() const -> std::size_t {
        return world.system<physics_system>().space().body_count();
    }

    auto clear_ground(vec3i cell) -> void {
        grid_->set_voxel(cell * units, voxels::air);
    }

    static constexpr float32 floor_y = static_cast<float32>((ground + 1) * units);

    ecs::world world;

private:
    world_grid* grid_ = nullptr;
};

}  // namespace

// см. docs/architecture/world.md#мировая-сетка
TEST_CASE("a fixture sits in the chunk under it, takes the cells its box touches and stands in physics", "[fixture]") {
    yard y;
    const auto chest = y.standing(100.0F, 100.0F, {15.0F, 11.0F, 11.0F});

    REQUIRE(y.grid().seat_fixture(chest));
    REQUIRE(y.world.get<fixture_component>(chest).is_seated());
    REQUIRE(y.world.get<fixture_component>(chest).get_chunk() == vec3i{0, 0, 0});
    REQUIRE(y.grid().find_chunk({0, 0, 0})->get_fixtures().size() == 1);

    REQUIRE(y.kind_at({12, ground, 12}) == occupant_kind::terrain);
    REQUIRE(y.kind_at({12, ground + 1, 12}) == occupant_kind::fixture);
    REQUIRE(y.kind_at({12, ground + 2, 12}) == occupant_kind::fixture);
    REQUIRE(y.kind_at({12, ground + 3, 12}) == occupant_kind::empty);
    REQUIRE(y.fixture_cells({9, ground + 1, 9}, {15, ground + 3, 15}) == 3 * 2 * 3);
    REQUIRE(y.grid().fixture_at({12, ground + 1, 12}) == chest);
    REQUIRE_FALSE(y.grid().plant_cover({12, ground + 1, 12}, 1).has_value());

    REQUIRE(traits_of(occupant_kind::fixture).solid);
    REQUIRE_FALSE(traits_of(occupant_kind::fixture).opaque);
    REQUIRE_FALSE(traits_of(occupant_kind::fixture).shades);

    const auto& space = y.world.system<physics_system>().space();
    REQUIRE(space.body_count() == 1);
    std::vector<physics::body_id> met;
    static_cast<void>(space.overlap(
        nullptr, physics::upright_box({99.0F, 90.0F, 99.0F}, {101.0F, 92.0F, 101.0F}), physics::every_layer, met
    ));
    REQUIRE(met.size() == 1);
    REQUIRE(space.motion_of(met.front()) == physics::body_motion::fixed);
    REQUIRE(physics_system::owner_entity(space.owner_of(met.front())) == chest);
    REQUIRE(space.box_of(met.front()).half.y == 5.5F);
}

TEST_CASE("a fixture smaller than a cell takes one cell, one wider than two cells takes three a side", "[fixture]") {
    yard y;
    const auto small = y.standing(100.0F, 100.0F, {4.0F, 4.0F, 4.0F});
    REQUIRE(y.grid().seat_fixture(small));
    REQUIRE(y.fixture_cells({9, ground + 1, 9}, {15, ground + 3, 15}) == 1);

    const auto wide = y.standing(300.0F, 300.0F, {20.0F, 6.0F, 20.0F});
    REQUIRE(y.grid().seat_fixture(wide));
    REQUIRE(y.fixture_cells({33, ground + 1, 33}, {41, ground + 3, 41}) == 3 * 3);
}

TEST_CASE("a fixture marks its cells for particles, and a cell two fixtures share stays theirs while either stands",
          "[fixture]") {
    yard y;
    const grid_voxels field{y.grid()};
    const vec3i shared{12, ground + 1, 12};
    REQUIRE_FALSE(field.holds_fixture(shared));

    const auto first  = y.standing(100.0F, 100.0F, {4.0F, 4.0F, 4.0F});
    const auto second = y.standing(101.0F, 101.0F, {4.0F, 4.0F, 4.0F});
    REQUIRE(y.grid().seat_fixture(first));
    REQUIRE(y.grid().seat_fixture(second));
    REQUIRE(field.holds_fixture(shared));
    REQUIRE_FALSE(field.holds_fixture(shared + vec3i{0, 1, 0}));
    REQUIRE_FALSE(field.holds_fixture(shared + vec3i{1, 0, 0}));
    REQUIRE(field.probe(shared).fixture);
    REQUIRE_FALSE(field.probe(shared).solid);
    REQUIRE(field.probe(shared - vec3i{0, 1, 0}).solid);
    REQUIRE_FALSE(field.probe(shared - vec3i{0, 1, 0}).fixture);

    y.grid().unseat_fixture(first);
    REQUIRE(field.holds_fixture(shared));
    REQUIRE(y.grid().fixture_at(shared) == second);

    y.grid().unseat_fixture(second);
    REQUIRE_FALSE(field.holds_fixture(shared));
    REQUIRE(y.kind_at(shared) == occupant_kind::empty);
}

TEST_CASE("a fixture with no solid box takes no seat, no cells and no body", "[fixture]") {
    yard y;
    const auto bare = y.standing(100.0F, 100.0F, {15.0F, 11.0F, 11.0F}, spatial_layer::prop);
    REQUIRE_FALSE(y.grid().seat_fixture(bare));
    REQUIRE_FALSE(y.world.get<fixture_component>(bare).is_seated());
    REQUIRE(y.fixture_cells({9, ground + 1, 9}, {15, ground + 3, 15}) == 0);
    REQUIRE(y.bodies() == 0);
}

// см. docs/architecture/world.md#мировая-сетка
TEST_CASE("a fixture stands while any cell under it holds and breaks into the journal when none does", "[fixture]") {
    yard y;
    const auto chest = y.standing(100.0F, 100.0F, {15.0F, 11.0F, 11.0F});
    REQUIRE(y.grid().seat_fixture(chest));

    for (int32 z = 11; z <= 13; ++z) {
        for (int32 x = 11; x <= 13; ++x) {
            if (x != 13 || z != 13) {
                y.clear_ground({x, ground, z});
            }
        }
    }
    REQUIRE(y.world.get<fixture_component>(chest).is_seated());
    REQUIRE(y.grid().take_broken_fixtures().empty());

    y.clear_ground({13, ground, 13});
    REQUIRE_FALSE(y.world.get<fixture_component>(chest).is_seated());
    REQUIRE(y.world.get<fixture_component>(chest).is_broken());
    REQUIRE(y.grid().take_broken_fixtures() == std::vector{chest});
    REQUIRE(y.grid().take_broken_fixtures().empty());
    REQUIRE(y.fixture_cells({9, ground + 1, 9}, {15, ground + 3, 15}) == 0);
    REQUIRE(y.bodies() == 0);

    y.world.system<world_grid_system>().update(0.0F);
    REQUIRE_FALSE(y.world.get<fixture_component>(chest).is_seated());
}

TEST_CASE("a fixture with no ground under it breaks as soon as it is seated", "[fixture]") {
    yard y;
    y.clear_ground({12, ground, 12});
    const auto small = y.standing(100.0F, 100.0F, {4.0F, 4.0F, 4.0F});
    static_cast<void>(y.grid().seat_fixture(small));
    REQUIRE(y.world.get<fixture_component>(small).is_broken());
    REQUIRE(y.grid().take_broken_fixtures() == std::vector{small});
}

// см. docs/architecture/world.md#мировая-сетка
TEST_CASE("carving breaks the fixtures its box touches and cuts the terrain", "[fixture]") {
    yard y;
    const auto near = y.standing(100.0F, 100.0F, {15.0F, 11.0F, 11.0F});
    const auto far  = y.standing(300.0F, 300.0F, {15.0F, 11.0F, 11.0F});
    REQUIRE(y.grid().seat_fixture(near));
    REQUIRE(y.grid().seat_fixture(far));

    REQUIRE(y.grid().carve({13, ground + 1, 12}, {14, ground + 1, 12}) == 0);
    REQUIRE(y.world.get<fixture_component>(near).is_broken());
    REQUIRE(y.world.get<fixture_component>(far).is_seated());
    REQUIRE(y.grid().take_broken_fixtures() == std::vector{near});

    REQUIRE(y.grid().carve({0, ground, 0}, {1, ground, 1}) == 4);
    REQUIRE(y.kind_at({0, ground, 0}) == occupant_kind::empty);
    REQUIRE(y.world.get<fixture_component>(far).is_seated());
    REQUIRE(y.bodies() == 1);
}

TEST_CASE("clearing a fixture cell breaks the fixture", "[fixture]") {
    yard y;
    const auto chest = y.standing(100.0F, 100.0F, {15.0F, 11.0F, 11.0F});
    REQUIRE(y.grid().seat_fixture(chest));
    y.grid().clear_cell({12, ground + 2, 12});
    REQUIRE(y.grid().take_broken_fixtures() == std::vector{chest});
    REQUIRE(y.kind_at({12, ground + 1, 12}) == occupant_kind::empty);
    REQUIRE(y.grid().plant_cover({12, ground + 1, 12}, 1).has_value());
}

TEST_CASE("a removed fixture leaves its chunk, its cells and physics", "[fixture]") {
    yard y;
    const auto chest = y.standing(100.0F, 100.0F, {15.0F, 11.0F, 11.0F});
    y.world.system<world_grid_system>().update(0.0F);
    REQUIRE(y.world.get<fixture_component>(chest).is_seated());

    y.world.destroy(chest);
    REQUIRE(y.grid().find_chunk({0, 0, 0})->get_fixtures().empty());
    REQUIRE(y.fixture_cells({9, ground + 1, 9}, {15, ground + 3, 15}) == 0);
    REQUIRE(y.bodies() == 0);
    REQUIRE(y.grid().take_broken_fixtures().empty());
}

TEST_CASE("unloading the column takes a fixture out of the world, loading it back seats it again", "[fixture]") {
    yard y;
    const auto chest = y.standing(100.0F, 100.0F, {15.0F, 11.0F, 11.0F});
    y.world.system<world_grid_system>().update(0.0F);
    REQUIRE(y.bodies() == 1);

    y.grid().unload_column({0, 0});
    REQUIRE_FALSE(y.world.get<fixture_component>(chest).is_seated());
    REQUIRE_FALSE(y.world.get<fixture_component>(chest).is_broken());
    REQUIRE(y.bodies() == 0);

    y.world.system<world_grid_system>().update(0.0F);
    REQUIRE_FALSE(y.world.get<fixture_component>(chest).is_seated());

    y.load({0, 0});
    y.world.system<world_grid_system>().update(0.0F);
    REQUIRE(y.world.get<fixture_component>(chest).is_seated());
    REQUIRE(y.bodies() == 1);
    REQUIRE(y.kind_at({12, ground + 1, 12}) == occupant_kind::fixture);
}

TEST_CASE("a fixture reaching into a neighbour chunk marks its cells there, also when the neighbour loads later", "[fixture]") {
    yard y;
    const auto chest = y.standing(510.0F, 100.0F, {15.0F, 11.0F, 11.0F});
    REQUIRE(y.grid().seat_fixture(chest));
    REQUIRE(y.world.get<fixture_component>(chest).get_chunk() == vec3i{0, 0, 0});
    REQUIRE(y.kind_at({63, ground + 1, 12}) == occupant_kind::fixture);
    REQUIRE_FALSE(y.grid().cell_at({64, ground + 1, 12}).has_value());

    y.load({1, 0});
    REQUIRE(y.kind_at({64, ground + 1, 12}) == occupant_kind::fixture);
    REQUIRE(y.kind_at({65, ground + 1, 12}) == occupant_kind::empty);

    y.grid().unseat_fixture(chest);
    REQUIRE(y.kind_at({64, ground + 1, 12}) == occupant_kind::empty);
    REQUIRE(y.kind_at({63, ground + 1, 12}) == occupant_kind::empty);
}

// см. docs/architecture/world.md#мировая-сетка
TEST_CASE("seating and unseating a fixture across a chunk seam names both chunks in the occupancy log", "[fixture]") {
    yard y;
    y.load({1, 0});
    const auto chest = y.standing(510.0F, 100.0F, {15.0F, 11.0F, 11.0F});
    const auto names = [&](uint64 since, vec3i chunk) {
        const auto noted = y.grid().occupancy_changes_since(since);
        return noted && std::ranges::contains(*noted, occupancy_change{.chunk = chunk});
    };

    const uint64 before_seat = y.grid().occupancy_serial();
    REQUIRE(y.grid().seat_fixture(chest));
    REQUIRE(y.kind_at({64, ground + 1, 12}) == occupant_kind::fixture);
    CHECK(names(before_seat, {0, 0, 0}));
    CHECK(names(before_seat, {1, 0, 0}));

    const uint64 before_unseat = y.grid().occupancy_serial();
    y.grid().unseat_fixture(chest);
    CHECK(names(before_unseat, {0, 0, 0}));
    CHECK(names(before_unseat, {1, 0, 0}));
}
