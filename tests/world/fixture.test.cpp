#include <catch2/catch_test_macros.hpp>

import std;

import vw.core;
import vw.world.content;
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

    auto load(
        vec2i column, std::optional<vec3i> blocked = {}
    ) -> void {
        load_into(*grid_, column, blocked);
    }

    auto load_into(
        world_grid& target, vec2i column, std::optional<vec3i> blocked = {}
    ) -> void {
        auto model = vw::content::model_draft::create({side, side, side});
        for (int32 y = 0; y <= ground; ++y) {
            for (int32 z = 0; z < side; ++z) {
                for (int32 x = 0; x < side; ++x) {
                    model->set_voxel({x, y, z}, color_ids::brown[4]).value();
                }
            }
        }
        if (blocked) {
            model->set_voxel({blocked->x, blocked->y, blocked->z}, color_ids::gray[8]).value();
        }
        static_cast<void>(target.place_chunk(
            {column.x, 0, column.y},
            std::make_shared<vw::content::chunk_volume>(
                world.system<vw::ecs::model_system>().publish_static(std::move(*model)).value()
            )
        ));
        target.register_column(column, {0});
    }

    [[nodiscard]] auto grid() -> world_grid& {
        return *grid_;
    }

    [[nodiscard]] auto standing(
        float32 x, float32 z, const vec3f& size, layer_mask layers = spatial_layer::solid
    ) -> entity {
        const auto made =
            world.create()
                .with<hierarchy_component>()
                .with<transform_component>()
                .with<spatial_component>()
                .get_entity();
        world.modify(made).with(
            collider_component{{
                collider_box{
                    .name     = "body",
                    .position = {0.0F, size.y * 0.5F, 0.0F},
                    .size     = size,
                    .layers   = layers
                },
            }}
        );
        world.edit<ecs::spatial_component>(made).layer = spatial_layer::fixture;
        world.edit<ecs::transform_component>(made).set_position({x, floor_y, z});
        world.modify(made).with<fixture_component>();
        return made;
    }

    [[nodiscard]] auto kind_at(
        vec3i at
    ) -> occupant_kind {
        const auto here = grid_->cell_at(at);
        return here ? here->kind : occupant_kind::empty;
    }

    [[nodiscard]] auto fixture_cells(
        vec3i low, vec3i high
    ) -> int32 {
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

    auto clear_ground(
        vec3i cell
    ) -> void {
        grid_->set_voxel(cell * units, color_ids::air);
    }

    static constexpr float32 floor_y = static_cast<float32>((ground + 1) * units);

    ecs::world world;

private:
    world_grid* grid_ = nullptr;
};

}  // namespace

// см. docs/architecture/world.md#мировая-сетка
TEST_CASE(
    "a fixture sits in the chunk under it, takes the cells its box touches and stands in physics",
    "[fixture]"
) {
    yard y;
    const auto chest = y.standing(100.0F, 100.0F, {15.0F, 11.0F, 11.0F});

    REQUIRE(y.grid().seat_fixture(chest));
    REQUIRE(y.world.get<fixture_component>(chest).is_seated());
    REQUIRE(y.world.get<fixture_component>(chest).get_chunk() == vec3i{0, 0, 0});
    REQUIRE(y.grid().get_fixtures().size() == 1);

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
        nullptr,
        physics::upright_box({99.0F, 90.0F, 99.0F}, {101.0F, 92.0F, 101.0F}),
        physics::every_layer,
        met
    ));
    REQUIRE(met.size() == 1);
    REQUIRE(space.motion_of(met.front()) == physics::body_motion::fixed);
    REQUIRE(physics_system::owner_entity(space.owner_of(met.front())) == chest);
    REQUIRE(space.box_of(met.front()).half.y == 5.5F);
}

TEST_CASE(
    "a fixture smaller than a cell takes one cell, one wider than two cells takes three a side",
    "[fixture]"
) {
    yard y;
    const auto small = y.standing(100.0F, 100.0F, {4.0F, 4.0F, 4.0F});
    REQUIRE(y.grid().seat_fixture(small));
    REQUIRE(y.fixture_cells({9, ground + 1, 9}, {15, ground + 3, 15}) == 1);

    const auto wide = y.standing(300.0F, 300.0F, {20.0F, 6.0F, 20.0F});
    REQUIRE(y.grid().seat_fixture(wide));
    REQUIRE(y.fixture_cells({33, ground + 1, 33}, {41, ground + 3, 41}) == 3 * 3);
}

TEST_CASE(
    "a fixture marks its cells and a conflicting fixture leaves them unchanged", "[fixture]"
) {
    yard y;
    const grid_voxels field{y.grid()};
    const vec3i shared{12, ground + 1, 12};
    REQUIRE_FALSE(field.holds_fixture(shared));

    const auto first  = y.standing(100.0F, 100.0F, {4.0F, 4.0F, 4.0F});
    const auto second = y.standing(101.0F, 101.0F, {4.0F, 4.0F, 4.0F});
    REQUIRE(y.grid().seat_fixture(first));
    const auto serial = y.grid().occupancy_serial();
    REQUIRE_FALSE(y.grid().seat_fixture(second));
    REQUIRE(y.grid().occupancy_serial() == serial);
    REQUIRE(y.bodies() == 1);
    REQUIRE(field.holds_fixture(shared));
    REQUIRE_FALSE(field.holds_fixture(shared + vec3i{0, 1, 0}));
    REQUIRE_FALSE(field.holds_fixture(shared + vec3i{1, 0, 0}));
    REQUIRE(field.probe(shared).fixture);
    REQUIRE_FALSE(field.probe(shared).solid);
    REQUIRE(field.probe(shared - vec3i{0, 1, 0}).solid);
    REQUIRE_FALSE(field.probe(shared - vec3i{0, 1, 0}).fixture);

    y.grid().unseat_fixture(second);
    REQUIRE(field.holds_fixture(shared));
    REQUIRE(y.grid().fixture_at(shared) == first);

    y.grid().unseat_fixture(first);
    REQUIRE_FALSE(field.holds_fixture(shared));
    REQUIRE(y.kind_at(shared) == occupant_kind::empty);
}

TEST_CASE(
    "a fixture with no solid box takes no seat, no cells and no body", "[fixture]"
) {
    yard y;
    const auto bare = y.standing(100.0F, 100.0F, {15.0F, 11.0F, 11.0F}, spatial_layer::prop);
    REQUIRE_FALSE(y.grid().seat_fixture(bare));
    REQUIRE_FALSE(y.world.get<fixture_component>(bare).is_seated());
    REQUIRE(y.fixture_cells({9, ground + 1, 9}, {15, ground + 3, 15}) == 0);
    REQUIRE(y.bodies() == 0);
}

// см. docs/architecture/world.md#мировая-сетка
TEST_CASE(
    "a fixture stands while any cell under it holds and breaks into the journal when none does",
    "[fixture]"
) {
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

TEST_CASE(
    "a fixture with no ground under it breaks as soon as it is seated", "[fixture]"
) {
    yard y;
    y.clear_ground({12, ground, 12});
    const auto small = y.standing(100.0F, 100.0F, {4.0F, 4.0F, 4.0F});
    static_cast<void>(y.grid().seat_fixture(small));
    REQUIRE(y.world.get<fixture_component>(small).is_broken());
    REQUIRE(y.grid().take_broken_fixtures() == std::vector{small});
}

// см. docs/architecture/world.md#мировая-сетка
TEST_CASE(
    "carving breaks the fixtures its box touches and cuts the terrain", "[fixture]"
) {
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

TEST_CASE(
    "clearing a fixture cell breaks the fixture", "[fixture]"
) {
    yard y;
    const auto chest = y.standing(100.0F, 100.0F, {15.0F, 11.0F, 11.0F});
    REQUIRE(y.grid().seat_fixture(chest));
    y.grid().clear_cell({12, ground + 2, 12});
    REQUIRE(y.grid().take_broken_fixtures() == std::vector{chest});
    REQUIRE(y.kind_at({12, ground + 1, 12}) == occupant_kind::empty);
    REQUIRE(y.grid().plant_cover({12, ground + 1, 12}, 1).has_value());
}

TEST_CASE(
    "a removed fixture leaves its chunk, its cells and physics", "[fixture]"
) {
    yard y;
    const auto chest = y.standing(100.0F, 100.0F, {15.0F, 11.0F, 11.0F});
    y.world.system<world_grid_system>().update(0.0F);
    REQUIRE(y.world.get<fixture_component>(chest).is_seated());

    y.world.destroy(chest);
    REQUIRE(y.grid().get_fixtures().empty());
    REQUIRE(y.fixture_cells({9, ground + 1, 9}, {15, ground + 3, 15}) == 0);
    REQUIRE(y.bodies() == 0);
    REQUIRE(y.grid().take_broken_fixtures().empty());
}

TEST_CASE(
    "unloading the column takes a fixture out of the world, loading it back seats it again",
    "[fixture]"
) {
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

TEST_CASE(
    "a fixture crossing into an unknown column waits until its whole footprint is known",
    "[fixture]"
) {
    yard y;
    const auto chest  = y.standing(510.0F, 100.0F, {15.0F, 11.0F, 11.0F});
    const auto serial = y.grid().occupancy_serial();
    const auto unknown =
        y.grid().seat_fixture(chest, {.low = {62, ground + 1, 11}, .high = {64, ground + 2, 13}});
    REQUIRE_FALSE(unknown);
    CHECK(unknown.error() == placement_error::unknown_column);
    REQUIRE_FALSE(y.grid().seat_fixture(chest));
    REQUIRE_FALSE(y.world.get<fixture_component>(chest).is_seated());
    REQUIRE(y.grid().occupancy_serial() == serial);
    REQUIRE(y.bodies() == 0);
    REQUIRE(y.kind_at({63, ground + 1, 12}) == occupant_kind::empty);
    REQUIRE_FALSE(y.grid().cell_at({64, ground + 1, 12}).has_value());

    y.load({1, 0});
    REQUIRE(y.grid().seat_fixture(chest));
    REQUIRE(y.world.get<fixture_component>(chest).get_chunk() == vec3i{0, 0, 0});
    REQUIRE(y.kind_at({64, ground + 1, 12}) == occupant_kind::fixture);
    REQUIRE(y.kind_at({65, ground + 1, 12}) == occupant_kind::empty);

    y.grid().unseat_fixture(chest);
    REQUIRE(y.kind_at({64, ground + 1, 12}) == occupant_kind::empty);
    REQUIRE(y.kind_at({63, ground + 1, 12}) == occupant_kind::empty);
}

// см. docs/architecture/world.md#мировая-сетка
TEST_CASE(
    "seating and unseating a fixture across a chunk seam names both chunks in the occupancy log",
    "[fixture]"
) {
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

TEST_CASE(
    "placement pages preserve sorted owners and invalidate cached chunks during growth",
    "[fixture][placement]"
) {
    placement_index index;
    const entity first{2, 7};
    const entity second{3, 9};
    const vec3i low{-1, -65, 7};
    REQUIRE(index.reserve({.low = low, .high = low}, first));
    REQUIRE(index.at(low) == first);
    CHECK(index.chunk_count() == 1);
    CHECK(index.page_count() == 1);
    CHECK(index.probe({-7, -71, 1}).open_side == 1);
    CHECK(index.probe({-9, -65, 7}).open_side == 8);
    CHECK(index.probe({-65, -65, 7}).open_side == 64);
    const physics::cell_box conflict{.low = low - vec3i{1, 0, 0}, .high = low};
    CHECK_FALSE(index.reserve(conflict, second));
    CHECK(index.at(low - vec3i{1, 0, 0}) == invalid_entity);
    CHECK(index.at(low) == first);
    index.erase({.low = low, .high = low}, entity{first.index, first.generation + 1});
    CHECK(index.at(low) == first);
    for (int32 i = 0; i < 96; ++i) {
        const vec3i at{i * 64, 128, 128};
        REQUIRE(index.reserve({.low = at, .high = at}, second));
        CHECK(index.at(low) == first);
    }
    for (int32 i = 0; i < 96; ++i) {
        const vec3i at{i * 64, 128, 128};
        index.erase({.low = at, .high = at}, second);
        CHECK(index.at(low) == first);
    }
    index.erase({.low = low, .high = low}, first);
    CHECK(index.chunk_count() == 0);
    CHECK(index.page_count() == 0);
    CHECK(index.probe(low).open_side == 64);
}

TEST_CASE(
    "placement mask rank handles every bit and page compaction", "[fixture][placement]"
) {
    placement_index index;
    for (int32 bit = 511; bit >= 0; --bit) {
        const vec3i at{bit & 7, bit >> 6, (bit >> 3) & 7};
        REQUIRE(index.reserve({.low = at, .high = at}, entity{static_cast<uint32>(bit), 3}));
    }
    const entity other{900, 4};
    REQUIRE(index.reserve({.low = {8, 0, 0}, .high = {8, 0, 0}}, other));
    REQUIRE(index.page_count() == 2);
    for (int32 bit = 0; bit < 512; ++bit) {
        const vec3i at{bit & 7, bit >> 6, (bit >> 3) & 7};
        const entity owner{static_cast<uint32>(bit), 3};
        REQUIRE(index.at(at) == owner);
    }
    for (int32 bit = 511; bit >= 0; --bit) {
        const vec3i at{bit & 7, bit >> 6, (bit >> 3) & 7};
        const entity owner{static_cast<uint32>(bit), 3};
        index.erase({.low = at, .high = at}, owner);
    }
    CHECK(index.page_count() == 1);
    CHECK(index.at({8, 0, 0}) == other);
    index.erase({.low = {8, 0, 0}, .high = {8, 0, 0}}, other);
    CHECK(index.chunk_count() == 0);
}

TEST_CASE(
    "strict placement rejects cover while legacy seating replaces only its own cells",
    "[fixture][placement]"
) {
    yard y;
    REQUIRE(y.grid().plant_cover({12, ground + 1, 12}, 2));
    REQUIRE(y.grid().plant_cover({13, ground + 1, 12}, 3));
    const auto chest = y.standing(100.0F, 100.0F, {4.0F, 4.0F, 4.0F});
    const physics::cell_box footprint{.low = {12, ground + 1, 12}, .high = {12, ground + 1, 12}};
    const auto serial   = y.grid().occupancy_serial();
    const auto revision = y.grid().read_cover({0, 0, 0}).revision();
    const auto strict   = y.grid().seat_fixture(chest, footprint);
    REQUIRE_FALSE(strict);
    CHECK(strict.error() == placement_error::cover_conflict);
    CHECK(y.grid().occupancy_serial() == serial);
    CHECK(y.grid().read_cover({0, 0, 0}).revision() == revision);
    CHECK(y.bodies() == 0);
    const auto cursor = y.grid().edit_serial();
    REQUIRE(y.grid().seat_fixture(chest));
    const auto changes = y.grid().edits_since(cursor);
    REQUIRE(changes);
    REQUIRE(changes->size() == 1);
    REQUIRE(changes->front().fixtures.size() == 1);
    REQUIRE(changes->front().cover.size() == 1);
    const auto& removed = changes->front().cover.front();
    CHECK(removed.cell == footprint.low);
    CHECK(removed.before == 2);
    CHECK(removed.after == 0);
    CHECK(y.grid().cell_at(footprint.low)->kind == occupant_kind::fixture);
    CHECK(y.grid().cover_at({12, ground + 1, 12}) == 0);
    CHECK(y.grid().cell_at({13, ground + 1, 12})->kind == occupant_kind::grass);
    y.grid().unseat_fixture(chest);
    CHECK(y.grid().cell_at(footprint.low)->kind == occupant_kind::empty);
}

TEST_CASE(
    "a larger explicit footprint keeps a precise collider and logical carve removal",
    "[fixture][placement]"
) {
    yard y;
    const auto chest = y.standing(100.0F, 100.0F, {4.0F, 4.0F, 4.0F});
    const physics::cell_box footprint{.low = {12, ground + 1, 12}, .high = {13, ground + 1, 12}};
    REQUIRE(y.grid().seat_fixture(chest, footprint));
    CHECK(y.grid().fixture_at({13, ground + 1, 12}) == chest);
    const auto& space = y.world.system<physics_system>().space();
    const auto exact  = space.cast_ray(
        nullptr, {100.0F, 110.0F, 100.0F}, {100.0F, 80.0F, 100.0F}, spatial_layer::fixture
    );
    REQUIRE(exact);
    const auto beside = space.cast_ray(
        nullptr, {108.0F, 110.0F, 100.0F}, {108.0F, 80.0F, 100.0F}, spatial_layer::fixture
    );
    CHECK_FALSE(beside);
    CHECK(y.grid().carve({13, ground + 1, 12}, {13, ground + 1, 12}) == 0);
    CHECK(y.world.get<fixture_component>(chest).is_broken());
    CHECK(y.grid().get_fixtures().empty());
    CHECK(y.bodies() == 0);
}

TEST_CASE(
    "placement validation rejects undersized footprints terrain and nonfinite later boxes without "
    "effects",
    "[fixture][placement]"
) {
    yard y;
    const auto large = y.standing(100.0F, 100.0F, {15.0F, 11.0F, 11.0F});
    const physics::cell_box small{.low = {12, ground + 1, 12}, .high = {12, ground + 1, 12}};
    const auto serial     = y.grid().occupancy_serial();
    const auto undersized = y.grid().seat_fixture(large, small);
    REQUIRE_FALSE(undersized);
    CHECK(undersized.error() == placement_error::invalid_footprint);
    const auto bad = y.standing(300.0F, 300.0F, {4.0F, 4.0F, 4.0F});
    y.world.edit<collider_component>(bad).add_box({
        .name     = "bad",
        .position = {std::numeric_limits<float32>::quiet_NaN(), 2.0F, 0.0F},
        .size     = {4.0F, 4.0F, 4.0F},
        .layers   = spatial_layer::solid,
    });
    const auto invalid =
        y.grid().seat_fixture(bad, {.low = {37, ground + 1, 37}, .high = {37, ground + 1, 37}});
    REQUIRE_FALSE(invalid);
    CHECK(invalid.error() == placement_error::invalid_footprint);
    const auto buried = y.standing(200.0F, 200.0F, {4.0F, 4.0F, 4.0F});
    y.world.edit<transform_component>(buried).set_position(
        {200.0F, static_cast<float32>(ground * units), 200.0F}
    );
    const auto terrain =
        y.grid().seat_fixture(buried, {.low = {24, ground, 24}, .high = {25, ground, 25}});
    REQUIRE_FALSE(terrain);
    CHECK(terrain.error() == placement_error::terrain_conflict);
    const auto floating = y.standing(400.0F, 400.0F, {4.0F, 4.0F, 4.0F});
    y.world.edit<transform_component>(floating).set_position(
        {400.0F, static_cast<float32>((ground + 2) * units), 400.0F}
    );
    const auto unsupported = y.grid().seat_fixture(
        floating, {.low = {49, ground + 2, 49}, .high = {50, ground + 2, 50}}
    );
    REQUIRE_FALSE(unsupported);
    CHECK(unsupported.error() == placement_error::no_support);
    CHECK(y.grid().occupancy_serial() == serial);
    CHECK(y.grid().get_fixtures().empty());
    CHECK(y.bodies() == 0);
    CHECK_FALSE(y.world.get<fixture_component>(large).is_seated());
}

TEST_CASE(
    "one fixture survives unloading any of its four footprint columns until the last",
    "[fixture][placement]"
) {
    yard y;
    y.load({1, 0});
    y.load({0, 1});
    y.load({1, 1});
    const auto chest = y.standing(512.0F, 512.0F, {15.0F, 11.0F, 15.0F});
    REQUIRE(y.grid().seat_fixture(chest));
    REQUIRE(y.grid().get_fixtures().size() == 1);
    REQUIRE(y.bodies() == 1);
    for (const vec3i at :
         {vec3i{63, ground + 1, 63},
          vec3i{64, ground + 1, 63},
          vec3i{63, ground + 1, 64},
          vec3i{64, ground + 1, 64}}) {
        CHECK(y.grid().fixture_at(at) == chest);
    }
    y.grid().unload_column({0, 0});
    CHECK(y.world.get<fixture_component>(chest).is_seated());
    CHECK_FALSE(y.world.get<fixture_component>(chest).is_broken());
    CHECK_FALSE(y.grid().cell_at({63, ground + 1, 63}));
    CHECK(y.grid().get_fixtures().size() == 1);
    CHECK(y.bodies() == 1);
    y.clear_ground({64, ground, 63});
    y.clear_ground({63, ground, 64});
    y.clear_ground({64, ground, 64});
    CHECK(y.world.get<fixture_component>(chest).is_seated());
    CHECK(y.grid().take_broken_fixtures().empty());
    y.load({0, 0});
    CHECK(y.grid().fixture_at({63, ground + 1, 63}) == chest);
    y.grid().unload_column({1, 0});
    y.grid().unload_column({0, 1});
    y.grid().unload_column({1, 1});
    REQUIRE(y.world.get<fixture_component>(chest).is_seated());
    y.grid().unload_column({0, 0});
    CHECK_FALSE(y.world.get<fixture_component>(chest).is_seated());
    CHECK_FALSE(y.world.get<fixture_component>(chest).is_broken());
    CHECK(y.grid().get_fixtures().empty());
    CHECK(y.bodies() == 0);
    CHECK(y.grid().fixture_at({63, ground + 1, 63}) == invalid_entity);
}

TEST_CASE(
    "terrain reloading over retained placement reports and removes its single owner",
    "[fixture][placement]"
) {
    yard y;
    y.load({1, 0});
    const auto chest = y.standing(510.0F, 100.0F, {15.0F, 11.0F, 11.0F});
    REQUIRE(y.grid().seat_fixture(chest));
    y.grid().unload_column({1, 0});
    REQUIRE(y.world.get<fixture_component>(chest).is_seated());
    y.load({1, 0}, vec3i{0, ground + 1, 12});
    REQUIRE(y.grid().placement_conflicts().size() == 1);
    CHECK(y.grid().placement_conflicts()[0].owner == chest);
    CHECK(y.grid().placement_conflicts()[0].cell == vec3i{64, ground + 1, 12});
    CHECK(y.grid().placement_conflicts()[0].reason == placement_conflict_reason::terrain);
    CHECK(y.world.get<fixture_component>(chest).is_broken());
    CHECK(y.grid().take_broken_fixtures() == std::vector{chest});
    CHECK(y.bodies() == 0);
    CHECK(y.grid().fixture_at({63, ground + 1, 12}) == invalid_entity);
    CHECK(y.grid().fixture_at({64, ground + 1, 12}) == invalid_entity);
    CHECK(y.grid().cell_at({64, ground + 1, 12})->kind == occupant_kind::terrain);
    y.grid().clear_placement_conflicts();
    CHECK(y.grid().placement_conflicts().empty());
}

TEST_CASE(
    "known air holds a fixture without a terrain model and queries find its precise body",
    "[fixture][placement]"
) {
    world w;
    auto grid   = std::make_unique<world_grid>(w, units);
    auto& field = *grid;
    w.system<world_grid_system>().set_grid(std::move(grid));
    auto ground_model = vw::content::model_draft::create({side, side, side});
    ground_model->fill(color_ids::brown[4]).value();
    static_cast<void>(field.place_chunk(
        {0, 0, 0},
        std::make_shared<vw::content::chunk_volume>(
            w.system<vw::ecs::model_system>().publish_static(std::move(*ground_model)).value()
        )
    ));
    field.register_column({0, 0}, {0});
    const entity chest =
        w.create().with<transform_component>().with<spatial_component>().get_entity();
    w.edit<transform_component>(chest).set_position({100.0F, 512.0F, 100.0F});
    w.edit<spatial_component>(chest).layer = spatial_layer::fixture;
    w.modify(chest)
        .with(
            collider_component{{
                collider_box{
                    .name     = "body",
                    .position = {0.0F, 2.0F, 0.0F},
                    .size     = {4.0F, 4.0F, 4.0F},
                    .layers   = spatial_layer::solid
                },
            }}
        )
        .with<fixture_component>();
    REQUIRE(field.seat_fixture(chest, {.low = {12, 64, 12}, .high = {12, 64, 12}}));
    CHECK(field.find_chunk({0, 1, 0}) == nullptr);
    CHECK(field.cell_at({12, 64, 12})->kind == occupant_kind::fixture);
    const grid_voxels voxels{field};
    CHECK(voxels.holds_fixture({12, 64, 12}));
    CHECK(voxels.probe({12, 64, 12}).fixture);
    CHECK_FALSE(voxels.probe({12, 64, 12}).solid);
    CHECK(voxels.probe({2, 64, 12}).open_side == 8);
    CHECK(voxels.cube_at({12, 64, 12}).kind == physics::cell_kind::open);
    std::array<uint8, 1> solid{1};
    REQUIRE(voxels.read({.low = {12, 64, 12}, .high = {12, 64, 12}}, solid));
    CHECK(solid[0] == 0);
    const auto& bodies = w.system<physics_system>().space();
    const auto exact   = bodies.cast_ray(
        nullptr, {100.0F, 530.0F, 100.0F}, {100.0F, 500.0F, 100.0F}, spatial_layer::fixture
    );
    REQUIRE(exact);
    CHECK_FALSE(bodies.cast_ray(
        nullptr, {96.0F, 530.0F, 100.0F}, {96.0F, 500.0F, 100.0F}, spatial_layer::fixture
    ));
    w.destroy(chest);
    CHECK(field.fixture_at({12, 64, 12}) == invalid_entity);
    CHECK(bodies.body_count() == 0);
}

TEST_CASE(
    "a fixture belongs to its actual grid until explicit release", "[fixture][placement]"
) {
    yard y;
    const auto chest = y.standing(100.0F, 100.0F, {4.0F, 4.0F, 4.0F});
    {
        world_grid local{y.world, units};
        y.load_into(local, {0, 0});
        REQUIRE(local.seat_fixture(chest));
        CHECK_FALSE(y.grid().seat_fixture(chest));
        y.grid().unseat_fixture(chest);
        CHECK(y.world.get<fixture_component>(chest).is_seated());
        CHECK(local.fixture_at({12, ground + 1, 12}) == chest);
        CHECK(local.get_fixtures().size() == 1);
        CHECK(y.bodies() == 1);
    }
    CHECK_FALSE(y.world.get<fixture_component>(chest).is_seated());
    CHECK(y.bodies() == 0);
    REQUIRE(y.grid().seat_fixture(chest));
    y.world.destroy(chest);
    CHECK(y.grid().get_fixtures().empty());
    CHECK(y.bodies() == 0);
}

TEST_CASE(
    "destroying an entity cleans its standalone fixture host", "[fixture][placement]"
) {
    yard y;
    world_grid local{y.world, units};
    y.load_into(local, {0, 0});
    const auto chest = y.standing(100.0F, 100.0F, {4.0F, 4.0F, 4.0F});
    REQUIRE(local.seat_fixture(chest));
    y.world.destroy(chest);
    CHECK(local.get_fixtures().empty());
    CHECK(local.fixture_at({12, ground + 1, 12}) == invalid_entity);
    CHECK(y.grid().get_fixtures().empty());
    CHECK(y.bodies() == 0);
}

TEST_CASE(
    "fixture pool relocation preserves ownership and replacement releases it",
    "[fixture][placement]"
) {
    yard y;
    const auto chest = y.standing(100.0F, 100.0F, {4.0F, 4.0F, 4.0F});
    REQUIRE(y.grid().seat_fixture(chest));
    y.world.registry().reserve<fixture_component>(1024);
    CHECK(y.world.get<fixture_component>(chest).is_seated());
    CHECK(y.grid().fixture_at({12, ground + 1, 12}) == chest);
    CHECK(y.bodies() == 1);
    y.world.modify(chest).with<fixture_component>();
    CHECK_FALSE(y.world.get<fixture_component>(chest).is_seated());
    CHECK(y.grid().get_fixtures().empty());
    CHECK(y.grid().fixture_at({12, ground + 1, 12}) == invalid_entity);
    CHECK(y.bodies() == 0);
    REQUIRE(y.grid().seat_fixture(chest));
    y.world.destroy(chest);
    CHECK(y.bodies() == 0);
}

TEST_CASE(
    "copying a seated fixture starts with fresh runtime ownership", "[fixture][placement]"
) {
    yard y;
    const auto chest = y.standing(100.0F, 100.0F, {4.0F, 4.0F, 4.0F});
    const auto copy  = y.standing(200.0F, 200.0F, {4.0F, 4.0F, 4.0F});
    REQUIRE(y.grid().seat_fixture(chest));
    y.world.modify(copy).with(fixture_component{y.world.get<fixture_component>(chest)});
    CHECK_FALSE(y.world.get<fixture_component>(copy).is_seated());
    CHECK(y.world.get<fixture_component>(chest).is_seated());
    REQUIRE(y.grid().seat_fixture(copy));
    CHECK(y.grid().get_fixtures().size() == 2);
    CHECK(y.bodies() == 2);
    y.world.destroy(chest);
    CHECK(y.world.get<fixture_component>(copy).is_seated());
    CHECK(y.grid().fixture_at({24, ground + 1, 24}) == copy);
    CHECK(y.bodies() == 1);
}

TEST_CASE(
    "moving fixture data leaves ownership with the source entity", "[fixture][placement]"
) {
    yard y;
    const auto chest = y.standing(100.0F, 100.0F, {4.0F, 4.0F, 4.0F});
    const auto moved = y.standing(200.0F, 200.0F, {4.0F, 4.0F, 4.0F});
    REQUIRE(y.grid().seat_fixture(chest));
    fixture_component transfer{std::move(y.world.edit<fixture_component>(chest))};
    y.world.modify(moved).with(std::move(transfer));
    CHECK(y.world.get<fixture_component>(chest).is_seated());
    CHECK_FALSE(y.world.get<fixture_component>(moved).is_seated());
    CHECK(y.grid().get_fixtures().size() == 1);
    CHECK(y.bodies() == 1);
    REQUIRE(y.grid().seat_fixture(moved));
    y.world.destroy(chest);
    CHECK(y.world.get<fixture_component>(moved).is_seated());
    CHECK(y.bodies() == 1);
    y.world.destroy(moved);
    CHECK(y.bodies() == 0);
}

TEST_CASE(
    "fixture data can outlive its owner and its standalone grid", "[fixture][placement]"
) {
    yard y;
    std::optional<fixture_component> transfer;
    const auto chest = y.standing(100.0F, 100.0F, {4.0F, 4.0F, 4.0F});
    {
        world_grid local{y.world, units};
        y.load_into(local, {0, 0});
        REQUIRE(local.seat_fixture(chest));
        transfer.emplace(std::move(y.world.edit<fixture_component>(chest)));
        y.world.destroy(chest);
        CHECK(local.get_fixtures().empty());
        CHECK(y.bodies() == 0);
    }
    transfer.reset();
    const auto second = y.standing(200.0F, 200.0F, {4.0F, 4.0F, 4.0F});
    {
        world_grid local{y.world, units};
        y.load_into(local, {0, 0});
        REQUIRE(local.seat_fixture(second));
        transfer.emplace(std::move(y.world.edit<fixture_component>(second)));
    }
    CHECK_FALSE(y.world.get<fixture_component>(second).is_seated());
    CHECK(y.bodies() == 0);
    transfer.reset();
    y.world.destroy(second);
}
