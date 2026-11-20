#include <catch2/catch_test_macros.hpp>

import std;
import vw.core;
import vw.world.content;
import vw.world;

using namespace vw;
using namespace vw::ecs;

namespace {

constexpr int32 fixture_units = 8;

auto fixture_pose(
    vec3i cell
) -> transform {
    transform result;
    result.set_position(
        {static_cast<float32>(cell.x * fixture_units + 4),
         static_cast<float32>(cell.y * fixture_units + 2),
         static_cast<float32>(cell.z * fixture_units + 4)}
    );
    return result;
}

auto fixture_cell(
    vec3i cell
) -> physics::cell_box {
    return {.low = cell, .high = cell};
}

class fixture_world {
public:
    fixture_world() : fixture_world([](world&, world_grid&) {}) {}

    template <typename Configure>
    explicit fixture_world(
        Configure&& configure
    ) {
        auto made = std::make_unique<world_grid>(w, fixture_units);
        grid_     = made.get();
        w.system<world_grid_system>().set_grid(std::move(made));
        configure(w, *grid_);
        for (const vec2i column : std::array<vec2i, 4>{{{0, 0}, {1, 0}, {0, 1}, {1, 1}}}) {
            load_into(*grid_, column);
        }
    }

    auto load_into(
        world_grid& grid, vec2i column
    ) -> void {
        auto model = vw::content::create_model_resource(
            w.resource<vw::content::model_registry>(), {64, 64, 64}
        );
        {
            auto writer = model.edit();
            for (int32 z = 0; z < chunk::size; ++z) {
                for (int32 x = 0; x < chunk::size; ++x) {
                    writer.set(x, 0, z, color_ids::brown[4]);
                }
            }
        }
        static_cast<void>(grid.place_chunk(
            {column.x, 0, column.y}, std::make_shared<vw::content::chunk_volume>(model)
        ));
        grid.register_column(column, {0});
    }

    [[nodiscard]] auto grid() -> world_grid& {
        return *grid_;
    }

    auto make_fixture(
        vec3i cell
    ) -> entity {
        const entity owner =
            w.create()
                .with<transform_component>()
                .with<collider_component>()
                .with<fixture_component>()
                .get_entity();
        w.edit<transform_component>(owner) = fixture_pose(cell);
        w.edit<collider_component>(owner).add_box(
            {.size = {4.0F, 4.0F, 4.0F}, .layers = spatial_layer::solid}
        );
        return owner;
    }

    auto seat(
        entity owner, vec3i cell
    ) -> void {
        REQUIRE(grid_->seat_fixture(owner, fixture_cell(cell)));
    }

    [[nodiscard]] auto entry(
        entity owner
    ) const -> const fixture_entry* {
        for (const auto& held : grid_->get_fixtures()) {
            if (held.owner == owner) {
                return &held;
            }
        }
        return nullptr;
    }

    [[nodiscard]] auto bodies() const -> std::size_t {
        return w.system<physics_system>().space().body_count();
    }

    [[nodiscard]] auto matter_at(
        vec3i cell
    ) const -> voxel {
        return grid_->get_voxel(cell * fixture_units);
    }

    [[nodiscard]] auto bodies_at(
        vec3i cell
    ) const -> std::vector<physics::body_id> {
        std::vector<physics::body_id> result;
        const vec3f centre = fixture_pose(cell).get_position();
        static_cast<void>(w.system<physics_system>().space().overlap(
            nullptr,
            physics::upright_box(
                centre - vec3f{1.0F, 1.0F, 1.0F}, centre + vec3f{1.0F, 1.0F, 1.0F}
            ),
            physics::every_layer,
            result
        ));
        return result;
    }

    world w;

private:
    world_grid* grid_ = nullptr;
};

struct fixture_publication_report {
    bool active                = false;
    bool coherent              = true;
    uint32 notifications       = 0;
    uint32 edit_notifications  = 0;
    uint32 chunk_notifications = 0;
    std::array<entity, 2> owners;
    std::array<vec3i, 2> prior{{{3, 1, 3}, {67, 1, 3}}};
    std::array<vec3i, 2> desired{{{3, 66, 3}, {67, 66, 3}}};
    vec3i cover_cell{4, 66, 3};
};

class fixture_publication_observer {
public:
    static constexpr std::string_view system_name = "fixture_publication_observer";
    using observed_components                     = component_list<world_grid_component>;

    fixture_publication_observer(
        world& w, world_grid& grid, fixture_publication_report& report
    )
        : world_(&w), grid_(&grid), report_(&report) {}

    auto update(
        float32
    ) -> void {}

    template <std::same_as<world_grid_component> C>
    auto on_add(
        entity
    ) -> void {
        observe(false);
    }

    template <std::same_as<world_grid_component> C>
    auto on_remove(
        entity
    ) -> void {}

    auto observe(
        bool edited
    ) -> void {
        if (!report_->active) {
            return;
        }
        ++report_->notifications;
        report_->edit_notifications += edited ? 1U : 0U;
        report_->chunk_notifications += edited ? 0U : 1U;
        const auto& space = world_->system<physics_system>().space();
        report_->coherent &= space.body_count() == 2 && grid_->get_fixtures().size() == 2 &&
            grid_->cover_at(report_->cover_cell) == 2;
        for (uint32 index = 0; index < report_->owners.size(); ++index) {
            const entity owner = report_->owners[index];
            const vec3i cell   = report_->desired[index];
            report_->coherent &= grid_->fixture_at(cell) == owner &&
                !grid_->fixture_at(report_->prior[index]).is_valid() &&
                !grid_->get_voxel((cell - vec3i{0, 1, 0}) * fixture_units).is_empty() &&
                world_->get<transform_component>(owner).get_position() ==
                    fixture_pose(cell).get_position();
            const auto found =
                std::ranges::find(grid_->get_fixtures(), owner, &fixture_entry::owner);
            if (found == grid_->get_fixtures().end() || found->bodies.size() != 1) {
                report_->coherent = false;
            } else {
                report_->coherent &=
                    space.box_of(found->bodies.front()).center == fixture_pose(cell).get_position();
            }
        }
    }

private:
    world* world_;
    world_grid* grid_;
    fixture_publication_report* report_;
};

}  // namespace

TEST_CASE(
    "a mixed transaction builds a known air support and seats a fixture atomically",
    "[world][transaction][fixture]"
) {
    fixture_world stand;
    const vec3i support{3, 65, 3};
    const vec3i cell    = support + vec3i{0, 1, 0};
    const entity owner  = stand.make_fixture(cell);
    const auto entities = stand.w.registry().alive_entities().size();
    auto edit           = stand.grid().begin_edit();
    REQUIRE(edit);
    REQUIRE(edit->set_voxel(support, color_ids::gray[8]));
    REQUIRE(edit->seat_fixture(owner, fixture_cell(cell)));
    CHECK(edit->fixture_at(cell) == owner);
    CHECK_FALSE(stand.grid().fixture_at(cell).is_valid());
    CHECK(stand.grid().find_chunk({0, 1, 0}) == nullptr);
    CHECK(stand.bodies() == 0);
    CHECK(stand.w.registry().alive_entities().size() == entities);
    const auto result = edit->commit();
    REQUIRE(result);
    CHECK(result->voxels == 1);
    CHECK(result->fixtures == 1);
    CHECK(stand.grid().fixture_at(cell) == owner);
    CHECK(stand.matter_at(support) == voxel{color_ids::gray[8]});
    CHECK(stand.w.get<fixture_component>(owner).is_seated());
    CHECK_FALSE(stand.w.get<fixture_component>(owner).is_broken());
    CHECK(stand.bodies_at(cell).size() == 1);
    CHECK(stand.w.registry().alive_entities().size() == entities + 1);
}

TEST_CASE(
    "a fixture can occupy terrain carved earlier in the same transaction",
    "[world][transaction][fixture]"
) {
    fixture_world stand;
    const vec3i cell{3, 1, 3};
    const entity owner = stand.make_fixture(cell);
    stand.grid().set_voxel(cell * fixture_units, color_ids::gray[8]);
    auto edit = stand.grid().begin_edit();
    REQUIRE(edit);
    REQUIRE(edit->carve(cell, cell) == 1);
    REQUIRE(edit->seat_fixture(owner, fixture_cell(cell)));
    CHECK(stand.matter_at(cell) == voxel{color_ids::gray[8]});
    REQUIRE(edit->commit());
    CHECK(stand.matter_at(cell).is_empty());
    CHECK(stand.grid().fixture_at(cell) == owner);
    CHECK(stand.bodies_at(cell).size() == 1);
}

TEST_CASE(
    "explicit fixture removal permits terrain filling without breaking the item",
    "[world][transaction][fixture]"
) {
    fixture_world stand;
    const vec3i cell{3, 1, 3};
    const entity owner = stand.make_fixture(cell);
    stand.seat(owner, cell);
    auto edit = stand.grid().begin_edit();
    REQUIRE(edit);
    REQUIRE(edit->unseat_fixture(owner));
    CHECK(edit->fixture_at(cell) == invalid_entity);
    CHECK(stand.grid().fixture_at(cell) == owner);
    REQUIRE(edit->set_voxel(cell, color_ids::gray[8]));
    const auto result = edit->commit();
    REQUIRE(result);
    CHECK(result->fixtures == 1);
    CHECK(stand.matter_at(cell) == voxel{color_ids::gray[8]});
    CHECK(stand.bodies() == 0);
    CHECK_FALSE(stand.w.get<fixture_component>(owner).is_seated());
    CHECK_FALSE(stand.w.get<fixture_component>(owner).is_broken());
    CHECK(stand.grid().take_broken_fixtures().empty());
}

TEST_CASE(
    "a staged fixture move preserves its old pose and collision until commit",
    "[world][transaction][fixture]"
) {
    fixture_world stand;
    const vec3i prior{3, 1, 3};
    const vec3i desired{9, 1, 3};
    const entity owner = stand.make_fixture(prior);
    stand.seat(owner, prior);
    const auto old_bodies = stand.entry(owner)->bodies;
    const transform pose  = fixture_pose(desired);
    auto edit             = stand.grid().begin_edit();
    REQUIRE(edit);
    REQUIRE(edit->move_fixture(owner, pose, fixture_cell(desired)));
    CHECK(edit->fixture_at(prior) == invalid_entity);
    CHECK(edit->fixture_at(desired) == owner);
    CHECK(stand.grid().fixture_at(prior) == owner);
    CHECK(
        stand.w.get<transform_component>(owner).get_position() == fixture_pose(prior).get_position()
    );
    CHECK(stand.entry(owner)->bodies == old_bodies);
    CHECK(stand.bodies_at(prior).size() == 1);
    CHECK(stand.bodies_at(desired).empty());
    REQUIRE(edit->set_voxel(prior, color_ids::gray[8]));
    const auto result = edit->commit();
    REQUIRE(result);
    CHECK(result->fixtures == 1);
    CHECK(stand.grid().fixture_at(desired) == owner);
    CHECK(stand.matter_at(prior) == voxel{color_ids::gray[8]});
    CHECK(stand.w.get<transform_component>(owner).get_position() == pose.get_position());
    CHECK(stand.bodies_at(prior).empty());
    REQUIRE(stand.entry(owner) != nullptr);
    REQUIRE(stand.entry(owner)->bodies.size() == 1);
    const auto& space = stand.w.system<physics_system>().space();
    CHECK(space.box_of(stand.entry(owner)->bodies.front()).center == pose.get_position());
    CHECK(space.box_of(stand.entry(owner)->bodies.front()).half == vec3f{2.0F, 2.0F, 2.0F});
    CHECK_FALSE(stand.w.get<fixture_component>(owner).is_broken());
}

TEST_CASE(
    "aborting mixed fixture terrain and cover edits preserves every published channel",
    "[world][transaction][fixture]"
) {
    fixture_world stand;
    const vec3i prior{3, 1, 3};
    const entity owner = stand.make_fixture(prior);
    stand.seat(owner, prior);
    const auto old_bodies = stand.entry(owner)->bodies;
    const auto old_root   = stand.grid().find_chunk({0, 0, 0})->get_model().identity();
    const auto serial     = stand.grid().occupancy_serial();
    const auto entities   = stand.w.registry().alive_entities().size();
    REQUIRE(stand.grid().plant_cover({12, 1, 12}, 1));
    {
        auto edit = stand.grid().begin_edit();
        REQUIRE(edit);
        REQUIRE(edit->move_fixture(owner, fixture_pose({9, 1, 3}), fixture_cell({9, 1, 3})));
        REQUIRE(edit->set_voxel({13, 1, 13}, color_ids::gray[8]));
        REQUIRE(edit->set_cover({12, 1, 12}, 2));
    }
    CHECK(stand.grid().fixture_at(prior) == owner);
    CHECK(
        stand.w.get<transform_component>(owner).get_position() == fixture_pose(prior).get_position()
    );
    CHECK(stand.entry(owner)->bodies == old_bodies);
    CHECK(stand.matter_at({13, 1, 13}).is_empty());
    CHECK(stand.grid().cover_at({12, 1, 12}) == 1);
    CHECK(stand.grid().find_chunk({0, 0, 0})->get_model().identity() == old_root);
    CHECK(stand.grid().occupancy_serial() == serial);
    CHECK(stand.w.registry().alive_entities().size() == entities);
}

TEST_CASE(
    "two staged fixtures conflict before either placement or terrain is published",
    "[world][transaction][fixture]"
) {
    fixture_world stand;
    const vec3i cell{3, 1, 3};
    const entity first  = stand.make_fixture(cell);
    const entity second = stand.make_fixture(cell);
    const auto entities = stand.w.registry().alive_entities().size();
    auto edit           = stand.grid().begin_edit();
    REQUIRE(edit);
    REQUIRE(edit->set_voxel({12, 1, 12}, color_ids::gray[8]));
    REQUIRE(edit->seat_fixture(first, fixture_cell(cell)));
    REQUIRE(edit->seat_fixture(second, fixture_cell(cell)).error() == world_edit_error::occupied);
    CHECK(edit->commit().error() == world_edit_error::occupied);
    CHECK_FALSE(stand.grid().fixture_at(cell).is_valid());
    CHECK(stand.bodies() == 0);
    CHECK(stand.matter_at({12, 1, 12}).is_empty());
    CHECK(stand.w.registry().alive_entities().size() == entities);
}

TEST_CASE(
    "mixed fixture and cover commands share the same occupancy rules",
    "[world][transaction][fixture]"
) {
    fixture_world stand;
    const vec3i cell{3, 1, 3};
    const entity owner = stand.make_fixture(cell);
    SECTION("cover already staged") {
        auto edit = stand.grid().begin_edit();
        REQUIRE(edit);
        REQUIRE(edit->set_cover(cell, 1));
        CHECK(edit->seat_fixture(owner, fixture_cell(cell)).error() == world_edit_error::occupied);
        CHECK(edit->commit().error() == world_edit_error::occupied);
        CHECK(stand.grid().cover_at(cell) == 0);
    }
    SECTION("fixture already staged") {
        auto edit = stand.grid().begin_edit();
        REQUIRE(edit);
        REQUIRE(edit->seat_fixture(owner, fixture_cell(cell)));
        CHECK(edit->set_cover(cell, 1).error() == world_edit_error::occupied);
        CHECK(edit->commit().error() == world_edit_error::occupied);
        CHECK_FALSE(stand.grid().fixture_at(cell).is_valid());
    }
    SECTION("clear cover before seating") {
        REQUIRE(stand.grid().plant_cover(cell, 1));
        auto edit = stand.grid().begin_edit();
        REQUIRE(edit);
        REQUIRE(edit->set_cover(cell, 0));
        REQUIRE(edit->seat_fixture(owner, fixture_cell(cell)));
        const auto result = edit->commit();
        REQUIRE(result);
        CHECK(result->fixtures == 1);
        CHECK(result->cover_cells == 1);
        CHECK(stand.grid().cover_at(cell) == 0);
        CHECK(stand.grid().fixture_at(cell) == owner);
    }
}

TEST_CASE(
    "strict fixture transaction errors leave all placements unpublished",
    "[world][transaction][fixture]"
) {
    fixture_world stand;
    vec3i cell{3, 1, 3};
    SECTION("unknown column") {
        cell               = {130, 1, 3};
        const entity owner = stand.make_fixture(cell);
        auto edit          = stand.grid().begin_edit();
        REQUIRE(edit);
        CHECK(
            edit->seat_fixture(owner, fixture_cell(cell)).error() ==
            world_edit_error::unknown_column
        );
        CHECK(edit->commit().error() == world_edit_error::unknown_column);
    }
    SECTION("unsupported staged terrain") {
        const entity owner = stand.make_fixture(cell);
        auto edit          = stand.grid().begin_edit();
        REQUIRE(edit);
        REQUIRE(edit->set_voxel(cell - vec3i{0, 1, 0}, color_ids::air));
        CHECK(
            edit->seat_fixture(owner, fixture_cell(cell)).error() == world_edit_error::no_support
        );
        CHECK(edit->commit().error() == world_edit_error::no_support);
        CHECK_FALSE(stand.matter_at(cell - vec3i{0, 1, 0}).is_empty());
    }
    SECTION("invalid footprint") {
        const entity owner = stand.make_fixture(cell);
        auto edit          = stand.grid().begin_edit();
        REQUIRE(edit);
        CHECK(
            edit->seat_fixture(owner, fixture_cell({4, 1, 3})).error() ==
            world_edit_error::invalid_region
        );
        CHECK(edit->commit().error() == world_edit_error::invalid_region);
    }
    SECTION("invalid owner") {
        auto edit = stand.grid().begin_edit();
        REQUIRE(edit);
        CHECK(
            edit->seat_fixture(invalid_entity, fixture_cell(cell)).error() ==
            world_edit_error::invalid_fixture
        );
        CHECK(edit->commit().error() == world_edit_error::invalid_fixture);
    }
    CHECK(stand.bodies() == 0);
    CHECK(stand.grid().get_fixtures().empty());
}

TEST_CASE(
    "final support validation rejects a fixture whose new support was removed later",
    "[world][transaction][fixture]"
) {
    fixture_world stand;
    const vec3i cell{3, 1, 3};
    const entity owner = stand.make_fixture(cell);
    const auto serial  = stand.grid().occupancy_serial();
    auto edit          = stand.grid().begin_edit();
    REQUIRE(edit);
    REQUIRE(edit->seat_fixture(owner, fixture_cell(cell)));
    REQUIRE(edit->set_voxel(cell - vec3i{0, 1, 0}, color_ids::air));
    CHECK(edit->commit().error() == world_edit_error::no_support);
    CHECK_FALSE(stand.grid().fixture_at(cell).is_valid());
    CHECK_FALSE(stand.matter_at(cell - vec3i{0, 1, 0}).is_empty());
    CHECK(stand.grid().occupancy_serial() == serial);
    CHECK(stand.bodies() == 0);
}

TEST_CASE(
    "a four column fixture has one physical owner and survives any remaining column",
    "[world][transaction][fixture]"
) {
    fixture_world stand;
    const vec3i cell{63, 1, 63};
    const entity owner = stand.make_fixture(cell);
    const physics::cell_box cells{.low = cell, .high = {64, 1, 64}};
    auto edit = stand.grid().begin_edit();
    REQUIRE(edit);
    REQUIRE(edit->seat_fixture(owner, cells));
    REQUIRE(edit->commit());
    for (int32 z = 63; z <= 64; ++z) {
        for (int32 x = 63; x <= 64; ++x) {
            CHECK(stand.grid().fixture_at({x, 1, z}) == owner);
        }
    }
    CHECK(stand.grid().get_fixtures().size() == 1);
    CHECK(stand.bodies() == 1);
    CHECK(stand.bodies_at({64, 1, 64}).empty());
    for (const vec2i column : std::array<vec2i, 3>{{{0, 0}, {1, 0}, {0, 1}}}) {
        stand.grid().unload_column(column);
        CHECK(stand.grid().fixture_at({64, 1, 64}) == owner);
        CHECK(stand.bodies() == 1);
    }
    const auto retained_bodies = stand.entry(owner)->bodies;
    const auto retained_serial = stand.grid().occupancy_serial();
    auto retained_edit         = stand.grid().begin_edit();
    REQUIRE(retained_edit);
    REQUIRE(retained_edit->seat_fixture(owner, cells));
    const auto retained_result = retained_edit->commit();
    REQUIRE(retained_result);
    CHECK(retained_result->fixtures == 0);
    CHECK(stand.entry(owner)->bodies == retained_bodies);
    CHECK(stand.grid().occupancy_serial() == retained_serial);
    stand.grid().unload_column({1, 1});
    CHECK(stand.grid().get_fixtures().empty());
    CHECK(stand.bodies() == 0);
    CHECK_FALSE(stand.w.get<fixture_component>(owner).is_broken());
}

TEST_CASE(
    "fixture transactions detect external physical component and pose changes",
    "[world][transaction][fixture]"
) {
    fixture_world stand;
    const vec3i cell{3, 1, 3};
    const entity owner = stand.make_fixture(cell);
    stand.w.modify(owner).with<spatial_component>();
    stand.w.edit<spatial_component>(owner).layer = spatial_layer::fixture;
    auto edit                                    = stand.grid().begin_edit();
    REQUIRE(edit);
    REQUIRE(edit->seat_fixture(owner, fixture_cell(cell)));
    SECTION("transform") {
        stand.w.edit<transform_component>(owner).translate({1.0F, 0.0F, 0.0F});
    }
    SECTION("collider") {
        stand.w.edit<collider_component>(owner).boxes.front().size.x = 6.0F;
    }
    SECTION("spatial layer") {
        stand.w.edit<spatial_component>(owner).layer = spatial_layer::character;
    }
    CHECK(edit->commit().error() == world_edit_error::stale);
    CHECK(stand.grid().get_fixtures().empty());
    CHECK(stand.bodies() == 0);
}

TEST_CASE(
    "a destroyed staged fixture cannot bind a reused entity slot", "[world][transaction][fixture]"
) {
    fixture_world stand;
    const vec3i cell{3, 1, 3};
    const entity owner = stand.make_fixture(cell);
    auto edit          = stand.grid().begin_edit();
    REQUIRE(edit);
    REQUIRE(edit->seat_fixture(owner, fixture_cell(cell)));
    stand.w.destroy(owner);
    const entity replacement = stand.make_fixture(cell);
    REQUIRE(replacement.index == owner.index);
    REQUIRE(replacement.generation != owner.generation);
    CHECK(edit->commit().error() == world_edit_error::stale);
    CHECK_FALSE(stand.w.get<fixture_component>(replacement).is_seated());
    CHECK(stand.grid().get_fixtures().empty());
    CHECK(stand.bodies() == 0);
}

TEST_CASE(
    "fixture transactions reject ownership by a different world grid",
    "[world][transaction][fixture]"
) {
    fixture_world stand;
    world_grid foreign{stand.w, fixture_units};
    stand.load_into(foreign, {0, 0});
    const vec3i cell{3, 1, 3};
    const entity owner = stand.make_fixture(cell);
    REQUIRE(foreign.seat_fixture(owner, fixture_cell(cell)));
    const auto bodies = stand.bodies();
    auto edit         = stand.grid().begin_edit();
    REQUIRE(edit);
    CHECK(
        edit->seat_fixture(owner, fixture_cell(cell)).error() == world_edit_error::invalid_fixture
    );
    CHECK(edit->commit().error() == world_edit_error::invalid_fixture);
    CHECK(foreign.fixture_at(cell) == owner);
    CHECK_FALSE(stand.grid().fixture_at(cell).is_valid());
    CHECK(stand.bodies() == bodies);
}

TEST_CASE(
    "fixture net noops preserve physical body ids and the world occupancy journal",
    "[world][transaction][fixture]"
) {
    fixture_world stand;
    const vec3i cell{3, 1, 3};
    const entity owner = stand.make_fixture(cell);
    stand.seat(owner, cell);
    const auto bodies = stand.entry(owner)->bodies;
    const auto serial = stand.grid().occupancy_serial();
    auto edit         = stand.grid().begin_edit();
    REQUIRE(edit);
    SECTION("repeat seat") {
        REQUIRE(edit->seat_fixture(owner, fixture_cell(cell)));
    }
    SECTION("remove and restore") {
        REQUIRE(edit->unseat_fixture(owner));
        REQUIRE(edit->seat_fixture(owner, fixture_cell(cell)));
    }
    SECTION("move away and return") {
        REQUIRE(edit->move_fixture(owner, fixture_pose({9, 1, 3}), fixture_cell({9, 1, 3})));
        REQUIRE(edit->move_fixture(owner, fixture_pose(cell), fixture_cell(cell)));
    }
    const auto result = edit->commit();
    REQUIRE(result);
    CHECK(result->fixtures == 0);
    CHECK(stand.entry(owner)->bodies == bodies);
    CHECK(stand.grid().occupancy_serial() == serial);
    CHECK(stand.grid().take_broken_fixtures().empty());
}

TEST_CASE(
    "two fixtures can swap cells after explicit removal in one transaction",
    "[world][transaction][fixture]"
) {
    fixture_world stand;
    const vec3i first_cell{3, 1, 3};
    const vec3i second_cell{9, 1, 3};
    const entity first  = stand.make_fixture(first_cell);
    const entity second = stand.make_fixture(second_cell);
    stand.seat(first, first_cell);
    stand.seat(second, second_cell);
    auto edit = stand.grid().begin_edit();
    REQUIRE(edit);
    REQUIRE(edit->unseat_fixture(first));
    REQUIRE(edit->unseat_fixture(second));
    REQUIRE(edit->move_fixture(first, fixture_pose(second_cell), fixture_cell(second_cell)));
    REQUIRE(edit->move_fixture(second, fixture_pose(first_cell), fixture_cell(first_cell)));
    CHECK(edit->fixture_at(first_cell) == second);
    CHECK(edit->fixture_at(second_cell) == first);
    const auto result = edit->commit();
    REQUIRE(result);
    CHECK(result->fixtures == 2);
    CHECK(stand.grid().fixture_at(first_cell) == second);
    CHECK(stand.grid().fixture_at(second_cell) == first);
    CHECK(stand.bodies() == 2);
    CHECK(stand.grid().take_broken_fixtures().empty());
}

TEST_CASE(
    "carving a moved fixture former location does not break its staged destination",
    "[world][transaction][fixture]"
) {
    fixture_world stand;
    const vec3i prior{3, 1, 3};
    const vec3i desired{9, 1, 3};
    const entity owner = stand.make_fixture(prior);
    stand.seat(owner, prior);
    auto edit = stand.grid().begin_edit();
    REQUIRE(edit);
    REQUIRE(edit->move_fixture(owner, fixture_pose(desired), fixture_cell(desired)));
    REQUIRE(edit->carve(prior, prior) == 0);
    REQUIRE(edit->commit());
    CHECK(stand.grid().fixture_at(desired) == owner);
    CHECK_FALSE(stand.w.get<fixture_component>(owner).is_broken());
    CHECK(stand.grid().take_broken_fixtures().empty());
    CHECK(stand.bodies_at(desired).size() == 1);
}

TEST_CASE(
    "explicit transaction removal is not silently seated again by the world system",
    "[world][transaction][fixture]"
) {
    fixture_world stand;
    const vec3i cell{3, 1, 3};
    const entity owner = stand.make_fixture(cell);
    stand.seat(owner, cell);
    {
        auto edit = stand.grid().begin_edit();
        REQUIRE(edit);
        REQUIRE(edit->unseat_fixture(owner));
        REQUIRE(edit->commit());
    }
    stand.w.system<world_grid_system>().update(0.0F);
    CHECK_FALSE(stand.grid().fixture_at(cell).is_valid());
    CHECK_FALSE(stand.w.get<fixture_component>(owner).is_seated());
    CHECK_FALSE(stand.w.get<fixture_component>(owner).is_broken());
    CHECK(stand.bodies() == 0);
    auto edit = stand.grid().begin_edit();
    REQUIRE(edit);
    REQUIRE(edit->unseat_fixture(owner));
    const auto result = edit->commit();
    REQUIRE(result);
    CHECK(result->fixtures == 0);
    REQUIRE(stand.grid().seat_fixture(owner, fixture_cell(cell)));
    CHECK(stand.grid().fixture_at(cell) == owner);
}

TEST_CASE(
    "fixture callbacks observe every final pose placement cover terrain and physical body",
    "[world][transaction][fixture]"
) {
    fixture_publication_report report;
    fixture_world stand{[&report](world& w, world_grid& grid) {
        w.add_system<fixture_publication_observer>(tick_stage::react, grid, report);
        w.watch_edits<transform_component>(
            {.owner  = &w.system<fixture_publication_observer>(),
             .invoke = +[](void* observer, entity) {
                 static_cast<fixture_publication_observer*>(observer)->observe(true);
             }}
        );
    }};
    report.owners = {stand.make_fixture(report.prior[0]), stand.make_fixture(report.prior[1])};
    for (uint32 index = 0; index < report.owners.size(); ++index) {
        stand.seat(report.owners[index], report.prior[index]);
    }
    report.active = true;
    auto edit     = stand.grid().begin_edit();
    REQUIRE(edit);
    for (uint32 index = 0; index < report.owners.size(); ++index) {
        const vec3i cell = report.desired[index];
        REQUIRE(edit->set_voxel(cell - vec3i{0, 1, 0}, color_ids::gray[8]));
        REQUIRE(edit->move_fixture(report.owners[index], fixture_pose(cell), fixture_cell(cell)));
    }
    REQUIRE(edit->set_voxel(report.cover_cell - vec3i{0, 1, 0}, color_ids::gray[8]));
    REQUIRE(edit->set_cover(report.cover_cell, 2));
    REQUIRE(edit->commit());
    CHECK(report.notifications >= 2);
    CHECK(report.edit_notifications >= 2);
    CHECK(report.chunk_notifications >= 2);
    CHECK(report.coherent);
    report.active = false;
}

TEST_CASE(
    "fixture moves transform local collision offsets axes and extents together",
    "[world][transaction][fixture]"
) {
    fixture_world stand;
    const vec3i prior{3, 1, 3};
    const vec3i desired{9, 1, 3};
    const entity owner                                             = stand.make_fixture(prior);
    stand.w.edit<collider_component>(owner).boxes.front().position = {1.0F, 0.0F, 0.0F};
    stand.seat(owner, prior);
    transform pose = fixture_pose(desired);
    pose.set_rotation_euler({0.0F, 1.57079632679F, 0.0F});
    pose.set_scale({2.0F, 1.0F, 1.0F});
    const physics::cell_box cells{.low = {8, 1, 2}, .high = {10, 1, 4}};
    auto edit = stand.grid().begin_edit();
    REQUIRE(edit);
    REQUIRE(edit->move_fixture(owner, pose, cells));
    REQUIRE(edit->commit());
    REQUIRE(stand.entry(owner) != nullptr);
    REQUIRE(stand.entry(owner)->bodies.size() == 1);
    const auto box =
        stand.w.system<physics_system>().space().box_of(stand.entry(owner)->bodies.front());
    CHECK(
        box.center ==
        pose.get_position() + math::rotation_matrix(pose.get_rotation()) * vec3f{2.0F, 0.0F, 0.0F}
    );
    CHECK(box.half == vec3f{4.0F, 2.0F, 2.0F});
    CHECK(box.axes == physics::axes_of(pose.get_rotation()));
    CHECK(stand.w.get<transform_component>(owner).get_rotation() == pose.get_rotation());
    CHECK(stand.w.get<transform_component>(owner).get_scale() == pose.get_scale());
    CHECK(stand.grid().fixture_at({8, 1, 2}) == owner);
    CHECK(stand.bodies_at(prior).empty());
}

TEST_CASE(
    "carving a newly staged fixture breaks its owner without creating physical bodies",
    "[world][transaction][fixture]"
) {
    fixture_world stand;
    const vec3i cell{3, 1, 3};
    const entity owner = stand.make_fixture(cell);
    auto edit          = stand.grid().begin_edit();
    REQUIRE(edit);
    REQUIRE(edit->seat_fixture(owner, fixture_cell(cell)));
    REQUIRE(edit->carve(cell, cell) == 0);
    CHECK(edit->fixture_at(cell) == invalid_entity);
    const auto result = edit->commit();
    REQUIRE(result);
    CHECK(result->fixtures == 1);
    CHECK_FALSE(stand.grid().fixture_at(cell).is_valid());
    CHECK_FALSE(stand.w.get<fixture_component>(owner).is_seated());
    CHECK(stand.w.get<fixture_component>(owner).is_broken());
    CHECK(stand.bodies() == 0);
    const auto broken = stand.grid().take_broken_fixtures();
    REQUIRE(broken.size() == 1);
    CHECK(broken.front() == owner);
}

TEST_CASE(
    "carving a moved fixture destination breaks the original owner at the final location",
    "[world][transaction][fixture]"
) {
    fixture_world stand;
    const vec3i prior{3, 1, 3};
    const vec3i desired{9, 1, 3};
    const entity owner = stand.make_fixture(prior);
    stand.seat(owner, prior);
    auto edit = stand.grid().begin_edit();
    REQUIRE(edit);
    REQUIRE(edit->move_fixture(owner, fixture_pose(desired), fixture_cell(desired)));
    REQUIRE(edit->carve(desired, desired) == 0);
    const auto result = edit->commit();
    REQUIRE(result);
    CHECK(result->fixtures == 1);
    CHECK_FALSE(stand.grid().fixture_at(prior).is_valid());
    CHECK_FALSE(stand.grid().fixture_at(desired).is_valid());
    CHECK(stand.w.get<fixture_component>(owner).is_broken());
    CHECK(
        stand.w.get<transform_component>(owner).get_position() ==
        fixture_pose(desired).get_position()
    );
    CHECK(stand.bodies() == 0);
    const auto broken = stand.grid().take_broken_fixtures();
    REQUIRE(broken.size() == 1);
    CHECK(broken.front() == owner);
}

TEST_CASE(
    "removing an initially pending fixture suppresses automatic seating without an occupancy "
    "change",
    "[world][transaction][fixture]"
) {
    fixture_world stand;
    const vec3i cell{3, 1, 3};
    const entity owner   = stand.make_fixture(cell);
    const entity control = stand.make_fixture({9, 1, 3});
    const auto serial    = stand.grid().occupancy_serial();
    auto edit            = stand.grid().begin_edit();
    REQUIRE(edit);
    REQUIRE(edit->unseat_fixture(owner));
    const auto result = edit->commit();
    REQUIRE(result);
    CHECK(result->fixtures == 1);
    CHECK(stand.grid().occupancy_serial() == serial);
    stand.w.system<world_grid_system>().update(0.0F);
    CHECK_FALSE(stand.grid().fixture_at(cell).is_valid());
    CHECK_FALSE(stand.w.get<fixture_component>(owner).is_seated());
    CHECK_FALSE(stand.w.get<fixture_component>(owner).is_broken());
    CHECK(stand.grid().fixture_at({9, 1, 3}) == control);
    CHECK(stand.bodies() == 1);
}

TEST_CASE(
    "nonphysical collider metadata changes do not invalidate a staged fixture",
    "[world][transaction][fixture]"
) {
    fixture_world stand;
    const vec3i cell{3, 1, 3};
    const entity owner = stand.make_fixture(cell);
    auto edit          = stand.grid().begin_edit();
    REQUIRE(edit);
    REQUIRE(edit->seat_fixture(owner, fixture_cell(cell)));
    auto& collider              = stand.w.edit<collider_component>(owner);
    collider.boxes.front().name = "renamed physical body";
    collider.boxes.push_back(
        {.name = "decoration", .size = {20.0F, 20.0F, 20.0F}, .layers = spatial_layer::none}
    );
    REQUIRE(edit->commit());
    CHECK(stand.grid().fixture_at(cell) == owner);
    CHECK(stand.bodies() == 1);
    REQUIRE(stand.entry(owner) != nullptr);
    CHECK(stand.entry(owner)->boxes.size() == 1);
}

TEST_CASE(
    "replacing the fixture component invalidates a captured unseated owner lifetime",
    "[world][transaction][fixture]"
) {
    fixture_world stand;
    const vec3i cell{3, 1, 3};
    const entity owner = stand.make_fixture(cell);
    const auto serial  = stand.grid().occupancy_serial();
    auto edit          = stand.grid().begin_edit();
    REQUIRE(edit);
    REQUIRE(edit->seat_fixture(owner, fixture_cell(cell)));
    SECTION("remove and add") {
        stand.w.modify(owner).without<fixture_component>().with<fixture_component>();
    }
    SECTION("replace in place") {
        stand.w.modify(owner).with<fixture_component>();
    }
    CHECK(stand.grid().occupancy_serial() == serial);
    CHECK(edit->commit().error() == world_edit_error::stale);
    CHECK_FALSE(stand.grid().fixture_at(cell).is_valid());
    CHECK_FALSE(stand.w.get<fixture_component>(owner).is_seated());
    CHECK(stand.bodies() == 0);
}

TEST_CASE(
    "malformed pose and collider quaternions cannot publish fixture geometry",
    "[world][transaction][fixture]"
) {
    fixture_world stand;
    const vec3i cell{3, 1, 3};
    const entity owner = stand.make_fixture(cell);
    SECTION("zero pose quaternion") {
        stand.w.edit<transform_component>(owner).set_rotation({0.0F, 0.0F, 0.0F, 0.0F});
    }
    SECTION("nonunit collider quaternion") {
        stand.w.edit<collider_component>(owner).boxes.front().rotation = {0.0F, 0.0F, 0.0F, 2.0F};
    }
    const auto serial = stand.grid().occupancy_serial();
    CHECK_FALSE(stand.grid().seat_fixture(owner));
    auto edit = stand.grid().begin_edit();
    REQUIRE(edit);
    CHECK(
        edit->seat_fixture(owner, fixture_cell(cell)).error() == world_edit_error::invalid_region
    );
    CHECK(edit->commit().error() == world_edit_error::invalid_region);
    CHECK(stand.grid().occupancy_serial() == serial);
    CHECK_FALSE(stand.grid().fixture_at(cell).is_valid());
    CHECK_FALSE(stand.w.get<fixture_component>(owner).is_seated());
    CHECK_FALSE(stand.w.get<fixture_component>(owner).is_broken());
    CHECK(stand.bodies() == 0);
    CHECK(stand.grid().get_fixtures().empty());
}

TEST_CASE(
    "terrain only support removal counts the fixture it breaks at publication",
    "[world][transaction][fixture]"
) {
    fixture_world stand;
    const vec3i cell{3, 1, 3};
    const vec3i support = cell - vec3i{0, 1, 0};
    const entity owner  = stand.make_fixture(cell);
    stand.seat(owner, cell);
    const auto prior_bodies = stand.entry(owner)->bodies;
    auto edit               = stand.grid().begin_edit();
    REQUIRE(edit);
    REQUIRE(edit->set_voxel(support, color_ids::air));
    CHECK(stand.grid().fixture_at(cell) == owner);
    CHECK(stand.entry(owner)->bodies == prior_bodies);
    CHECK(stand.bodies_at(cell).size() == 1);
    CHECK_FALSE(stand.matter_at(support).is_empty());
    const auto result = edit->commit();
    REQUIRE(result);
    CHECK(result->voxels == 1);
    CHECK(result->fixtures == 1);
    CHECK(stand.matter_at(support).is_empty());
    CHECK_FALSE(stand.grid().fixture_at(cell).is_valid());
    CHECK_FALSE(stand.w.get<fixture_component>(owner).is_seated());
    CHECK(stand.w.get<fixture_component>(owner).is_broken());
    CHECK(stand.bodies() == 0);
    const auto broken = stand.grid().take_broken_fixtures();
    REQUIRE(broken.size() == 1);
    CHECK(broken.front() == owner);
}

TEST_CASE(
    "destructive fixture carving cannot be reversed by reseating in the same transaction",
    "[world][transaction][fixture]"
) {
    fixture_world stand;
    const vec3i cell{3, 1, 3};
    const entity owner = stand.make_fixture(cell);
    bool published     = false;
    SECTION("published owner cannot be seated again") {
        published = true;
        stand.seat(owner, cell);
    }
    SECTION("new staged owner cannot be moved after carving") {}
    const auto prior_bodies =
        published ? stand.entry(owner)->bodies : std::vector<physics::body_id>{};
    const auto serial = stand.grid().occupancy_serial();
    auto edit         = stand.grid().begin_edit();
    REQUIRE(edit);
    if (!published) {
        REQUIRE(edit->seat_fixture(owner, fixture_cell(cell)));
    }
    REQUIRE(edit->carve(cell, cell) == 0);
    if (published) {
        CHECK(
            edit->seat_fixture(owner, fixture_cell(cell)).error() ==
            world_edit_error::invalid_fixture
        );
    } else {
        CHECK(
            edit->move_fixture(owner, fixture_pose({9, 1, 3}), fixture_cell({9, 1, 3})).error() ==
            world_edit_error::invalid_fixture
        );
    }
    CHECK(edit->commit().error() == world_edit_error::invalid_fixture);
    CHECK(stand.grid().occupancy_serial() == serial);
    CHECK(stand.w.get<fixture_component>(owner).is_seated() == published);
    CHECK_FALSE(stand.w.get<fixture_component>(owner).is_broken());
    CHECK(
        stand.w.get<transform_component>(owner).get_position() == fixture_pose(cell).get_position()
    );
    CHECK(stand.grid().take_broken_fixtures().empty());
    if (published) {
        CHECK(stand.grid().fixture_at(cell) == owner);
        CHECK(stand.entry(owner)->bodies == prior_bodies);
        CHECK(stand.bodies_at(cell).size() == 1);
    } else {
        CHECK_FALSE(stand.grid().fixture_at(cell).is_valid());
        CHECK(stand.bodies() == 0);
    }
}
