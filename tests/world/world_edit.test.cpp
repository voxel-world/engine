#include <catch2/catch_test_macros.hpp>

import std;
import vw.core;
import vw.world.content;
import vw.world;

using namespace vw;
using namespace vw::ecs;

namespace {

struct activation_report;

struct transaction_world {
    world w;
    world_grid grid{w, 8};

    transaction_world() {
        add_chunk({0, 0, 0});
        add_chunk({1, 0, 0});
    }

    explicit transaction_world(activation_report& report);

    auto add_chunk(
        vec3i coord
    ) -> void {
        auto model = vw::content::model_draft::create({64, 64, 64}).value();
        for (int32 z = 0; z < chunk::size; ++z) {
            for (int32 x = 0; x < chunk::size; ++x) {
                model.set_voxel({x, 0, z}, color_ids::brown[4]).value();
            }
        }
        static_cast<void>(grid.place_chunk(
            coord,
            std::make_shared<vw::content::chunk_volume>(
                w.system<vw::ecs::model_system>().publish_static(std::move(model)).value()
            )
        ));
        grid.register_column({coord.x, coord.z}, {coord.y});
    }

    [[nodiscard]] auto matter_at(
        vec3i cell
    ) const -> voxel {
        return grid.get_voxel(cell * grid.world_units_per_voxel());
    }

    [[nodiscard]] auto revision(
        vec3i coord
    ) const -> uint64 {
        return grid.find_chunk(coord)->get_model().read()->revision();
    }

    auto fixture(
        vec3i cell
    ) -> entity {
        const entity ent =
            w.create()
                .with<transform_component>()
                .with<collider_component>()
                .with<fixture_component>()
                .get_entity();
        w.edit<transform_component>(ent).set_position(
            {static_cast<float32>(cell.x * 8 + 4),
             static_cast<float32>(cell.y * 8 + 2),
             static_cast<float32>(cell.z * 8 + 4)}
        );
        w.edit<collider_component>(ent).add_box(
            {.size = {4.0F, 4.0F, 4.0F}, .layers = spatial_layer::solid}
        );
        REQUIRE(grid.seat_fixture(ent));
        return ent;
    }
};

struct activation_report {
    entity watched;
    vec3i cell;
    bool seen          = false;
    bool terrain_ready = false;
    bool fixture_gone  = false;
    std::size_t bodies = 0;
};

class activation_observer {
public:
    static constexpr std::string_view system_name = "transaction_activation_observer";
    using observed_components                     = component_list<spatial_component>;

    activation_observer(
        world& w, world_grid& grid, activation_report& report
    )
        : world_(&w), grid_(&grid), report_(&report) {}

    auto update(
        float32
    ) -> void {}

    template <std::same_as<spatial_component> C>
    auto on_add(
        entity ent
    ) -> void {
        if (ent == report_->watched) {
            report_->seen = true;
            report_->terrain_ready =
                !grid_->get_voxel(report_->cell * grid_->world_units_per_voxel()).is_empty();
            report_->fixture_gone = !grid_->fixture_at(report_->cell).is_valid();
            report_->bodies       = world_->system<physics_system>().space().body_count();
        }
    }

    template <std::same_as<spatial_component> C>
    auto on_remove(
        entity
    ) -> void {}

private:
    world* world_;
    world_grid* grid_;
    activation_report* report_;
};

transaction_world::transaction_world(
    activation_report& report
) {
    w.add_system<activation_observer>(tick_stage::react, grid, report);
    add_chunk({0, 0, 0});
    add_chunk({1, 0, 0});
}

struct materialization_report {
    bool active               = false;
    bool coherent             = true;
    uint32 notifications      = 0;
    uint32 edit_notifications = 0;
    uint8 kinds               = 0;
    uint8 cover_form          = 0;
    std::array<vec3i, 2> cells{{{2, 65, 3}, {66, 65, 3}}};
};

class materialization_observer {
public:
    static constexpr std::string_view system_name = "materialization_observer";
    using observed_components =
        component_list<model_component, transform_component, world_grid_component>;

    materialization_observer(
        world& w, world_grid& grid, materialization_report& report
    )
        : world_(&w), grid_(&grid), report_(&report) {}

    auto update(
        float32
    ) -> void {}

    template <typename C>
    auto on_add(
        entity
    ) -> void {
        if (!report_->active) {
            return;
        }
        ++report_->notifications;
        report_->kinds |= static_cast<uint8>(
            std::same_as<C, model_component> ?
                1U :
                std::same_as<C, transform_component> ?
                2U :
                4U
        );
        check();
    }

    auto observe_edit(
        entity
    ) -> void {
        if (report_->active) {
            ++report_->edit_notifications;
            check();
        }
    }

    auto check() -> void {
        for (const auto cell : report_->cells) {
            const auto* held = grid_->find_chunk({cell.x >> 6, cell.y >> 6, cell.z >> 6});
            if (held == nullptr) {
                report_->coherent = false;
                continue;
            }
            const auto ent = held->get_entity();
            auto& registry = world_->registry();
            if (!registry.has<model_component>(ent) || !registry.has<transform_component>(ent) ||
                !registry.has<world_grid_component>(ent)) {
                report_->coherent = false;
                continue;
            }
            const auto root = world_->system<model_system>().capture(ent);
            report_->coherent &= root.has_value() &&
                !held->get_voxel({cell.x & 63, cell.y & 63, cell.z & 63}).is_empty() &&
                registry.get<model_component>(ent).handle == held->get_model();
            if (report_->cover_form != 0) {
                report_->coherent &= grid_->cover_at(cell + vec3i{0, 1, 0}) == report_->cover_form;
            }
        }
    }

    template <typename C>
    auto on_remove(
        entity
    ) -> void {}

private:
    world* world_;
    world_grid* grid_;
    materialization_report* report_;
};

}  // namespace

TEST_CASE(
    "removing a terrain owner invalidates its staged edits", "[world][world_edit]"
) {
    transaction_world stand;
    const auto* target = stand.grid.find_chunk({0, 0, 0});
    REQUIRE(target);
    auto edit = stand.grid.begin_edit();
    REQUIRE(edit);
    REQUIRE(edit->set_voxel({65, 2, 3}, color_ids::gray[8]));
    REQUIRE(edit->set_voxel({3, 2, 3}, color_ids::gray[8]));
    stand.w.modify(target->get_entity()).without<model_component>();
    CHECK(edit->read_matter({3, 2, 3}).error() == world_edit_error::stale);
    CHECK(edit->set_voxel({3, 2, 3}, color_ids::gray[4]).error() == world_edit_error::stale);
    CHECK(edit->commit().error() == world_edit_error::stale);
    CHECK(stand.matter_at({65, 2, 3}).is_empty());
}

TEST_CASE(
    "world edits publish terrain and state across chunks together", "[world][transaction]"
) {
    transaction_world stand;
    auto& models           = stand.w.system<model_system>();
    const auto first_owner = stand.grid.find_chunk({0, 0, 0})->get_entity();
    auto old_first         = models.capture(first_owner);
    REQUIRE(old_first);
    const uint64 first  = stand.revision({0, 0, 0});
    const uint64 second = stand.revision({1, 0, 0});
    const uint64 serial = stand.grid.occupancy_serial();
    const grid_voxels physics{stand.grid};
    auto edit = stand.grid.begin_edit();
    REQUIRE(edit);
    REQUIRE(edit->fill_voxels({63, 2, 3}, {64, 2, 3}, color_ids::gray[8]) == 2);
    REQUIRE(edit->set_state({64, 2, 3}, voxel_state{9}));
    CHECK(stand.matter_at({63, 2, 3}).is_empty());
    CHECK(stand.matter_at({64, 2, 3}).is_empty());
    CHECK_FALSE(physics.solid_at({63, 2, 3}));
    CHECK(stand.grid.occupancy_serial() == serial);
    const auto result = edit->commit();
    REQUIRE(result);
    CHECK(result->voxels == 2);
    CHECK(result->states == 1);
    CHECK(result->chunks == 2);
    CHECK(physics.solid_at({63, 2, 3}));
    CHECK(physics.solid_at({64, 2, 3}));
    CHECK(stand.revision({0, 0, 0}) == first + 1);
    CHECK(stand.revision({1, 0, 0}) == second + 1);
    CHECK(stand.grid.get_state({64 * 8, 2 * 8, 3 * 8}) == voxel_state{9});
    CHECK(old_first->read().voxel_at({63, 2, 3}).is_empty());
    REQUIRE(stand.grid.occupancy_changes_since(serial)->size() == 2);
    CHECK(
        ::vw::content::model_diagnostics::inspect(stand.w.system<model_system>().store())
            .active_sessions == 0
    );
}

TEST_CASE(
    "world edit failure leaves every chunk and notification unchanged", "[world][transaction]"
) {
    transaction_world stand;
    stand.w.system<model_system>().refresh_bounds();
    stand.w.update(0.0F);
    stand.w.update(0.0F);
    const uint64 revision = stand.revision({0, 0, 0});
    const uint64 serial   = stand.grid.occupancy_serial();
    auto edit             = stand.grid.begin_edit();
    REQUIRE(edit);
    REQUIRE(edit->set_voxel({3, 2, 3}, color_ids::gray[8]));
    REQUIRE(
        edit->set_voxel({200, 2, 3}, color_ids::gray[8]).error() == world_edit_error::unknown_column
    );
    REQUIRE(edit->commit().error() == world_edit_error::unknown_column);
    CHECK(stand.revision({0, 0, 0}) == revision);
    CHECK(stand.grid.occupancy_serial() == serial);
    CHECK(stand.matter_at({3, 2, 3}).is_empty());
    stand.w.system<model_system>().refresh_bounds();
    CHECK(stand.w.changed<model_component>().empty());
    CHECK(stand.w.changed<model_bounds_component>().empty());
    CHECK(
        ::vw::content::model_diagnostics::inspect(stand.w.system<model_system>().store())
            .active_sessions == 0
    );
}

TEST_CASE(
    "world edit net noops retain cover revisions and read their own writes", "[world][transaction]"
) {
    transaction_world stand;
    REQUIRE(stand.grid.plant_cover({3, 1, 3}, 1));
    const uint64 revision    = stand.revision({0, 0, 0});
    const uint64 serial      = stand.grid.occupancy_serial();
    const auto look_revision = stand.grid.read_cover({0, 0, 0}).look_revision();
    auto edit                = stand.grid.begin_edit();
    REQUIRE(edit);
    REQUIRE(edit->set_voxel({3, 1, 3}, color_ids::gray[8]));
    REQUIRE(edit->fill_voxels({3, 1, 3}, {3, 1, 3}, color_ids::green[4], true) == 0);
    REQUIRE(edit->set_voxel({3, 1, 3}, color_ids::air));
    REQUIRE(edit->set_state({3, 1, 3}, voxel_state{9}));
    const auto result = edit->commit();
    REQUIRE(result);
    CHECK(result->voxels == 0);
    CHECK(result->states == 0);
    CHECK(result->chunks == 0);
    CHECK(stand.revision({0, 0, 0}) == revision);
    CHECK(stand.grid.occupancy_serial() == serial);
    CHECK(stand.grid.read_cover({0, 0, 0}).look_revision() == look_revision);
    REQUIRE(stand.grid.cell_at({3, 1, 3}));
    CHECK(stand.grid.cell_at({3, 1, 3})->kind == occupant_kind::grass);
}

TEST_CASE(
    "world edits preserve state only and canonical air semantics", "[world][transaction]"
) {
    transaction_world stand;
    const uint64 serial = stand.grid.occupancy_serial();
    auto edit           = stand.grid.begin_edit();
    REQUIRE(edit);
    REQUIRE(edit->set_state({3, 0, 3}, voxel_state{9}));
    const auto marked = edit->commit();
    REQUIRE(marked);
    CHECK(marked->voxels == 0);
    CHECK(marked->states == 1);
    CHECK(stand.grid.occupancy_serial() == serial);
    REQUIRE(stand.grid.get_state({3 * 8, 0, 3 * 8}) == voxel_state{9});
    auto remove = stand.grid.begin_edit();
    REQUIRE(remove);
    REQUIRE(remove->set_voxel({3, 0, 3}, color_ids::air));
    REQUIRE(remove->set_state({3, 0, 3}, voxel_state{7}));
    REQUIRE(remove->commit());
    CHECK(stand.grid.get_state({3 * 8, 0, 3 * 8}) == voxel_state{});
}

TEST_CASE(
    "world edits reject fixture conflicts without partial terrain publication",
    "[world][transaction]"
) {
    transaction_world stand;
    const entity fixture  = stand.fixture({4, 1, 3});
    const uint64 revision = stand.revision({0, 0, 0});
    const uint64 serial   = stand.grid.occupancy_serial();
    auto edit             = stand.grid.begin_edit();
    REQUIRE(edit);
    REQUIRE(edit->set_voxel({3, 1, 3}, color_ids::gray[8]));
    REQUIRE(edit->set_voxel({4, 1, 3}, color_ids::gray[8]).error() == world_edit_error::occupied);
    REQUIRE(edit->commit().error() == world_edit_error::occupied);
    CHECK(stand.matter_at({3, 1, 3}).is_empty());
    CHECK(stand.revision({0, 0, 0}) == revision);
    CHECK(stand.grid.occupancy_serial() == serial);
    CHECK(stand.grid.fixture_at({4, 1, 3}) == fixture);
    CHECK(stand.grid.fill_voxels({3, 1, 3}, {5, 1, 3}, color_ids::gray[8], true) == 2);
    CHECK(stand.matter_at({4, 1, 3}).is_empty());
    CHECK(stand.grid.fixture_at({4, 1, 3}) == fixture);
}

TEST_CASE(
    "multiple explicit carves accumulate removals and failure keeps fixtures",
    "[world][transaction]"
) {
    transaction_world stand;
    const entity first  = stand.fixture({3, 1, 3});
    const entity second = stand.fixture({5, 1, 3});
    auto failed         = stand.grid.begin_edit();
    REQUIRE(failed);
    REQUIRE(failed->carve({3, 1, 3}, {3, 1, 3}) == 0);
    REQUIRE(
        failed->set_voxel({200, 2, 3}, color_ids::gray[8]).error() ==
        world_edit_error::unknown_column
    );
    REQUIRE_FALSE(failed->commit());
    CHECK(stand.grid.fixture_at({3, 1, 3}) == first);
    CHECK(stand.grid.fixture_at({5, 1, 3}) == second);
    auto edit = stand.grid.begin_edit();
    REQUIRE(edit);
    REQUIRE(edit->carve({3, 1, 3}, {3, 1, 3}) == 0);
    REQUIRE(edit->carve({5, 1, 3}, {5, 1, 3}) == 0);
    const auto result = edit->commit();
    REQUIRE(result);
    CHECK(result->voxels == 0);
    CHECK_FALSE(stand.grid.fixture_at({3, 1, 3}).is_valid());
    CHECK_FALSE(stand.grid.fixture_at({5, 1, 3}).is_valid());
    const auto broken = stand.grid.take_broken_fixtures();
    CHECK(std::ranges::contains(broken, first));
    CHECK(std::ranges::contains(broken, second));
}

TEST_CASE(
    "a world edit can replace explicitly carved furniture with terrain", "[world][transaction]"
) {
    transaction_world stand;
    const entity fixture = stand.fixture({3, 1, 3});
    auto edit            = stand.grid.begin_edit();
    REQUIRE(edit);
    REQUIRE(edit->carve({3, 1, 3}, {3, 1, 3}) == 0);
    REQUIRE(edit->fill_voxels({3, 1, 3}, {3, 1, 3}, color_ids::gray[8], true) == 1);
    const auto result = edit->commit();
    REQUIRE(result);
    CHECK(result->voxels == 1);
    CHECK(stand.matter_at({3, 1, 3}) == voxel{color_ids::gray[8]});
    CHECK_FALSE(stand.grid.fixture_at({3, 1, 3}).is_valid());
    CHECK(std::ranges::contains(stand.grid.take_broken_fixtures(), fixture));
}

TEST_CASE(
    "world edit handles move abort reject busy writers and close on grid destruction",
    "[world][transaction]"
) {
    world_edit_transaction closed;
    CHECK(closed.commit().error() == world_edit_error::closed);
    transaction_world stand;
    {
        auto edit = stand.grid.begin_edit();
        REQUIRE(edit);
        REQUIRE(stand.grid.begin_edit().error() == world_edit_error::busy);
        REQUIRE(edit->set_voxel({3, 2, 3}, color_ids::gray[8]));
        auto moved = std::move(*edit);
        CHECK(edit->commit().error() == world_edit_error::closed);
        closed = std::move(moved);
        closed.abort();
    }
    CHECK(stand.matter_at({3, 2, 3}).is_empty());
    auto owner_edit = stand.w.system<model_system>().begin_transaction_edit(
        stand.grid.find_chunk({1, 0, 0})->get_entity()
    );
    REQUIRE(owner_edit);
    auto blocked = stand.grid.begin_edit();
    REQUIRE(blocked);
    REQUIRE(blocked->set_voxel({3, 2, 3}, color_ids::gray[8]));
    REQUIRE(blocked->set_voxel({64, 2, 3}, color_ids::gray[8]).error() == world_edit_error::busy);
    REQUIRE(blocked->commit().error() == world_edit_error::busy);
    CHECK(stand.matter_at({3, 2, 3}).is_empty());
    owner_edit->abort();
    {
        auto transient = std::make_unique<world_grid>(stand.w, 8);
        auto source    = vw::content::model_draft::create({64, 64, 64}).value();
        static_cast<void>(transient->place_chunk(
            {},
            std::make_shared<vw::content::chunk_volume>(
                stand.w.system<vw::ecs::model_system>().publish_static(std::move(source)).value()
            )
        ));
        transient->register_column({}, {0});
        auto edit = transient->begin_edit();
        REQUIRE(edit);
        REQUIRE(edit->set_voxel({3, 2, 3}, color_ids::gray[8]));
        REQUIRE(
            ::vw::content::model_diagnostics::inspect(stand.w.system<model_system>().store())
                .active_sessions == 1
        );
        closed = std::move(*edit);
        transient.reset();
    }
    CHECK(closed.commit().error() == world_edit_error::closed);
    CHECK(closed.set_voxel({}, color_ids::gray[8]).error() == world_edit_error::closed);
    CHECK(
        ::vw::content::model_diagnostics::inspect(stand.w.system<model_system>().store())
            .active_sessions == 0
    );
}

TEST_CASE(
    "world edits invalidate stale cached chunks before further appends", "[world][transaction]"
) {
    transaction_world stand;
    auto edit = stand.grid.begin_edit();
    REQUIRE(edit);
    REQUIRE(edit->set_voxel({3, 2, 3}, color_ids::gray[8]));
    stand.grid.unload_column({0, 0});
    REQUIRE(edit->set_state({3, 2, 3}, voxel_state{9}).error() == world_edit_error::stale);
    REQUIRE(edit->commit().error() == world_edit_error::stale);
    CHECK(
        ::vw::content::model_diagnostics::inspect(stand.w.system<model_system>().store())
            .active_sessions == 0
    );
}

TEST_CASE(
    "world edits reject unknown terrain and unsafe bounds without writes", "[world][transaction]"
) {
    transaction_world stand;
    stand.grid.register_column({2, 0}, {});
    const auto serial = stand.grid.occupancy_serial();
    auto missing      = stand.grid.begin_edit();
    REQUIRE(missing);
    REQUIRE(
        missing->set_voxel({192, 2, 3}, color_ids::gray[8]).error() ==
        world_edit_error::unknown_column
    );
    REQUIRE_FALSE(missing->commit());
    auto bounds = stand.grid.begin_edit();
    REQUIRE(bounds);
    REQUIRE(bounds->set_voxel({3, 2, 3}, color_ids::gray[8]));
    REQUIRE(
        bounds
            ->fill_voxels(
                {std::numeric_limits<int32>::min(), 0, 0},
                {std::numeric_limits<int32>::max(), 0, 0},
                color_ids::gray[8]
            )
            .error() == world_edit_error::invalid_region
    );
    REQUIRE_FALSE(bounds->commit());
    CHECK(stand.grid.occupancy_serial() == serial);
    CHECK(stand.matter_at({3, 2, 3}).is_empty());
    CHECK(stand.grid.fill_voxels({128, 2, 3}, {130, 2, 3}, color_ids::gray[8]) == 0);
}

TEST_CASE(
    "world transactions resolve negative world cells independently from world units",
    "[world][transaction]"
) {
    transaction_world stand;
    stand.add_chunk({-1, 0, 0});
    auto edit = stand.grid.begin_edit();
    REQUIRE(edit);
    REQUIRE(edit->fill_voxels({-1, 2, 3}, {0, 2, 3}, color_ids::gray[8]) == 2);
    REQUIRE(edit->commit());
    CHECK(stand.matter_at({-1, 2, 3}) == voxel{color_ids::gray[8]});
    CHECK(stand.matter_at({0, 2, 3}) == voxel{color_ids::gray[8]});
    stand.grid.set_voxel({-1, 2 * 8, 3 * 8}, color_ids::air);
    CHECK(stand.matter_at({-1, 2, 3}).is_empty());
    CHECK(stand.matter_at({0, 2, 3}) == voxel{color_ids::gray[8]});
}

TEST_CASE(
    "world edit activation callbacks see final terrain placements and colliders",
    "[world][transaction]"
) {
    activation_report report;
    transaction_world stand{report};
    stand.grid.set_voxel({3 * 8, 63 * 8, 3 * 8}, color_ids::brown[4]);
    auto source = vw::content::model_draft::create({64, 64, 64}).value();
    static_cast<void>(stand.grid.place_chunk(
        {0, 1, 0},
        std::make_shared<vw::content::chunk_volume>(
            stand.w.system<vw::ecs::model_system>().publish_static(std::move(source)).value()
        )
    ));
    stand.grid.register_column({0, 0}, {0, 1});
    const entity fixture = stand.fixture({3, 64, 3});
    const auto* target   = stand.grid.find_chunk({0, 1, 0});
    REQUIRE(target != nullptr);
    REQUIRE_FALSE(target->is_drawn());
    report.watched           = target->get_entity();
    report.cell              = {3, 64, 3};
    const auto before_bodies = stand.w.system<physics_system>().space().body_count();
    REQUIRE(before_bodies > 0);
    auto edit = stand.grid.begin_edit();
    REQUIRE(edit);
    REQUIRE(edit->carve({3, 64, 3}, {3, 64, 3}) == 0);
    REQUIRE(edit->set_voxel({3, 64, 3}, color_ids::gray[8]));
    REQUIRE(edit->commit());
    CHECK(report.seen);
    CHECK(report.terrain_ready);
    CHECK(report.fixture_gone);
    CHECK(report.bodies == before_bodies - 1);
    CHECK(std::ranges::contains(stand.grid.take_broken_fixtures(), fixture));
}

TEST_CASE(
    "known air terrain materializes with existing roots and private state", "[world][transaction]"
) {
    transaction_world stand;
    auto& models     = stand.w.system<model_system>();
    const auto roots = ::vw::content::model_diagnostics::inspect(models.store()).live_roots;
    world_read_context context{stand.grid};
    REQUIRE(context.read({0, 1, 0}).kind == world_chunk_kind::air);
    const grid_voxels field{stand.grid};
    CHECK_FALSE(field.solid_at({3, 65, 4}));
    const auto topology = stand.grid.topology_revision();
    const auto serial   = stand.grid.occupancy_serial();
    auto edit           = stand.grid.begin_edit();
    REQUIRE(edit);
    REQUIRE(edit->set_voxel({3, 65, 4}, color_ids::gray[8]));
    REQUIRE(edit->set_state({3, 65, 4}, voxel_state{7}));
    REQUIRE(edit->set_voxel({3, 2, 4}, color_ids::gray[8]));
    CHECK(stand.grid.find_chunk({0, 1, 0}) == nullptr);
    CHECK(::vw::content::model_diagnostics::inspect(models.store()).live_roots == roots);
    CHECK(stand.grid.occupancy_serial() == serial);
    const auto result = edit->commit();
    REQUIRE(result);
    CHECK(result->chunks == 2);
    CHECK(result->voxels == 2);
    CHECK(result->states == 1);
    CHECK(stand.grid.topology_revision() == topology + 1);
    CHECK(context.read({0, 1, 0}).kind == world_chunk_kind::data);
    const auto* held = stand.grid.find_chunk({0, 1, 0});
    REQUIRE(held != nullptr);
    CHECK(held->get_model().read()->world_units_per_voxel() == 1);
    CHECK(stand.grid.get_state({3 * 8, 65 * 8, 4 * 8}) == voxel_state{7});
    CHECK(stand.w.get<transform_component>(held->get_entity()).get_position() == vec3f{0, 512, 0});
    auto captured = models.capture(held->get_entity());
    REQUIRE(captured);
    CHECK(::vw::content::model_diagnostics::inspect(models.store()).live_roots == roots + 1);
    CHECK(field.solid_at({3, 65, 4}));
    captured->reset();
    stand.grid.unload_column({0, 0});
    CHECK(stand.grid.find_chunk({0, 1, 0}) == nullptr);
}

TEST_CASE(
    "known air abort no-op and busy failures publish no terrain owners", "[world][transaction]"
) {
    transaction_world stand;
    auto& models        = stand.w.system<model_system>();
    const auto roots    = ::vw::content::model_diagnostics::inspect(models.store()).live_roots;
    const auto topology = stand.grid.topology_revision();
    const auto serial   = stand.grid.occupancy_serial();
    {
        auto edit = stand.grid.begin_edit();
        REQUIRE(edit);
        REQUIRE(edit->set_voxel({3, 65, 3}, color_ids::gray[8]));
    }
    {
        auto edit = stand.grid.begin_edit();
        REQUIRE(edit);
        REQUIRE(edit->set_voxel({3, 65, 3}, color_ids::gray[8]));
        REQUIRE(edit->set_state({3, 65, 3}, voxel_state{7}));
        REQUIRE(edit->set_voxel({3, 65, 3}, color_ids::air));
        REQUIRE(edit->set_state({4, 65, 3}, voxel_state{7}));
        auto result = edit->commit();
        REQUIRE(result);
        CHECK(result->chunks == 0);
    }
    {
        auto busy = models.begin_transaction_edit(stand.grid.find_chunk({1, 0, 0})->get_entity());
        REQUIRE(busy);
        auto edit = stand.grid.begin_edit();
        REQUIRE(edit);
        REQUIRE(edit->set_voxel({3, 65, 3}, color_ids::gray[8]));
        REQUIRE(edit->set_voxel({66, 2, 3}, color_ids::gray[8]).error() == world_edit_error::busy);
        CHECK_FALSE(edit->commit());
    }
    CHECK(stand.grid.find_chunk({0, 1, 0}) == nullptr);
    CHECK(::vw::content::model_diagnostics::inspect(models.store()).live_roots == roots);
    CHECK(stand.grid.topology_revision() == topology);
    CHECK(stand.grid.occupancy_serial() == serial);
}

TEST_CASE(
    "materialized terrain callbacks see all roots components and owners", "[world][transaction]"
) {
    world w;
    world_grid grid{w, 8};
    materialization_report report;
    w.add_system<materialization_observer>(tick_stage::react, grid, report);
    grid.register_column({0, 0}, {});
    grid.register_column({1, 0}, {});
    w.watch_edits<model_component>(
        {.owner = &w.system<materialization_observer>(), .invoke = +[](void* observer, entity ent) {
             static_cast<materialization_observer*>(observer)->observe_edit(ent);
         }}
    );
    report.active = true;
    auto edit     = grid.begin_edit();
    REQUIRE(edit);
    for (const auto cell : report.cells) {
        REQUIRE(edit->set_voxel(cell, color_ids::gray[8]));
    }
    REQUIRE(edit->commit());
    CHECK(report.notifications == 6);
    CHECK(report.edit_notifications > 0);
    CHECK(report.kinds == 7);
    CHECK(report.coherent);
    report.active = false;
    const auto roots =
        ::vw::content::model_diagnostics::inspect(w.system<model_system>().store()).live_roots;
    REQUIRE(roots == 2);
    grid.unload_column({0, 0});
    grid.unload_column({1, 0});
    CHECK(
        ::vw::content::model_diagnostics::inspect(w.system<model_system>().store()).live_roots == 0
    );
}

TEST_CASE(
    "materialization initializes both directions of all six terrain seams", "[world][transaction]"
) {
    world w;
    world_grid grid{w};
    const vec3i center{0, 0, 0};
    grid.register_column({0, 0}, {-1, 1});
    grid.register_column({-1, 0}, {0});
    grid.register_column({1, 0}, {0});
    grid.register_column({0, -1}, {0});
    grid.register_column({0, 1}, {0});
    for (const auto face : spatial::cube::faces) {
        const auto coord = spatial::cube::normal_offset(face);
        auto resource    = vw::content::model_draft::create({64, 64, 64}).value();
        resource.fill(color_ids::gray[8]).value();
        REQUIRE(vw::content::scan_fill(resource.read()) == vw::content::model_fill::solid);
        REQUIRE(
            grid.place_chunk(
                coord,
                std::make_shared<vw::content::chunk_volume>(
                    w.system<vw::ecs::model_system>().publish_static(std::move(resource)).value()
                )
            ) != nullptr
        );
    }
    auto edit = grid.begin_edit();
    REQUIRE(edit);
    REQUIRE(edit->fill_voxels({0, 0, 0}, {63, 63, 63}, color_ids::gray[8]));
    REQUIRE(edit->commit());
    const auto* held = grid.find_chunk(center);
    REQUIRE(held != nullptr);
    CHECK(held->get_fill() == vw::content::model_fill::solid);
    CHECK(held->get_volume()->boundaries_are_solid());
    CHECK_FALSE(held->is_drawn());
    for (const auto face : spatial::cube::faces) {
        CHECK(held->get_volume()->has_boundary_slice(face));
        const auto* neighbor = grid.find_chunk(spatial::cube::normal_offset(face));
        REQUIRE(neighbor->is_solid());
        CHECK(neighbor->get_volume()->has_boundary_slice(spatial::cube::opposite(face)));
        CHECK(neighbor->get_volume()->is_boundary_solid(spatial::cube::opposite(face), 0, 0, 0));
    }
    grid.unload_column({0, 0});
    CHECK(grid.find_chunk(center) == nullptr);
    CHECK(grid.find_chunk({0, -1, 0}) == nullptr);
    CHECK(grid.find_chunk({0, 1, 0}) == nullptr);
}

TEST_CASE(
    "known air placement conflicts roll back and explicit carve permits materialization",
    "[world][transaction]"
) {
    transaction_world stand;
    stand.grid.set_voxel({3 * 8, 63 * 8, 3 * 8}, color_ids::gray[8]);
    const auto fixture = stand.fixture({3, 64, 3});
    auto& models       = stand.w.system<model_system>();
    const auto roots   = ::vw::content::model_diagnostics::inspect(models.store()).live_roots;
    const auto serial  = stand.grid.occupancy_serial();
    auto failed        = stand.grid.begin_edit();
    REQUIRE(failed);
    REQUIRE(failed->set_voxel({4, 65, 3}, color_ids::gray[8]));
    REQUIRE(
        failed->set_voxel({3, 64, 3}, color_ids::gray[8]).error() == world_edit_error::occupied
    );
    CHECK_FALSE(failed->commit());
    CHECK(stand.grid.find_chunk({0, 1, 0}) == nullptr);
    CHECK(stand.grid.fixture_at({3, 64, 3}) == fixture);
    CHECK(::vw::content::model_diagnostics::inspect(models.store()).live_roots == roots);
    CHECK(stand.grid.occupancy_serial() == serial);
    auto skipped = stand.grid.begin_edit();
    REQUIRE(skipped);
    REQUIRE(skipped->fill_voxels({3, 64, 3}, {3, 64, 3}, color_ids::gray[8], true) == 0);
    REQUIRE(skipped->commit()->chunks == 0);
    CHECK(stand.grid.find_chunk({0, 1, 0}) == nullptr);
    auto edit = stand.grid.begin_edit();
    REQUIRE(edit);
    REQUIRE(edit->carve({3, 64, 3}, {3, 64, 3}) == 0);
    REQUIRE(edit->set_voxel({3, 64, 3}, color_ids::gray[8]));
    REQUIRE(edit->commit());
    CHECK_FALSE(stand.grid.fixture_at({3, 64, 3}).is_valid());
    CHECK(stand.matter_at({3, 64, 3}) == voxel{color_ids::gray[8]});
}

TEST_CASE(
    "known air staging rejects late unknown and topology changes before publication",
    "[world][transaction]"
) {
    transaction_world stand;
    auto& models      = stand.w.system<model_system>();
    const auto roots  = ::vw::content::model_diagnostics::inspect(models.store()).live_roots;
    const auto serial = stand.grid.occupancy_serial();
    auto unknown      = stand.grid.begin_edit();
    REQUIRE(unknown);
    REQUIRE(unknown->set_voxel({3, 65, 3}, color_ids::gray[8]));
    REQUIRE(
        unknown->set_voxel({128, 65, 3}, color_ids::gray[8]).error() ==
        world_edit_error::unknown_column
    );
    CHECK_FALSE(unknown->commit());
    CHECK(stand.grid.occupancy_serial() == serial);
    auto stale = stand.grid.begin_edit();
    REQUIRE(stale);
    REQUIRE(stale->set_voxel({3, 65, 3}, color_ids::gray[8]));
    stand.grid.register_column({2, 0}, {});
    const auto changed_serial = stand.grid.occupancy_serial();
    REQUIRE(stale->commit().error() == world_edit_error::stale);
    CHECK(stand.grid.occupancy_serial() == changed_serial);
    CHECK(stand.grid.find_chunk({0, 1, 0}) == nullptr);
    CHECK(::vw::content::model_diagnostics::inspect(models.store()).live_roots == roots);
}

TEST_CASE(
    "known air materialization keeps negative levels sorted and unloads every owner",
    "[world][transaction]"
) {
    world w;
    world_grid grid{w, 8};
    grid.register_column({-1, -1}, {});
    auto edit = grid.begin_edit();
    REQUIRE(edit);
    REQUIRE(edit->set_voxel({-1, -65, -1}, color_ids::gray[8]));
    REQUIRE(edit->set_voxel({-1, 65, -1}, color_ids::gray[8]));
    REQUIRE(edit->set_voxel({-1, -1, -1}, color_ids::gray[8]));
    REQUIRE(edit->commit()->chunks == 3);
    CHECK(grid.get_voxel({-8, -520, -8}) == voxel{color_ids::gray[8]});
    CHECK(grid.get_voxel({-8, 520, -8}) == voxel{color_ids::gray[8]});
    CHECK(grid.get_voxel({-8, -8, -8}) == voxel{color_ids::gray[8]});
    CHECK(std::ranges::equal(grid.column_levels({-1, -1}), std::array<int32, 3>{-2, -1, 1}));
    CHECK(
        ::vw::content::model_diagnostics::inspect(w.system<model_system>().store()).live_roots == 3
    );
    grid.unload_column({-1, -1});
    CHECK(grid.chunk_count() == 0);
    CHECK(
        ::vw::content::model_diagnostics::inspect(w.system<model_system>().store()).live_roots == 0
    );
}

TEST_CASE(
    "mixed world edits publish cover above new boundary terrain without occupied chunks",
    "[world][transaction][cover]"
) {
    world w;
    world_grid grid{w, 8};
    grid.register_column({0, 0}, {});
    grid.register_column({-1, -1}, {});
    const auto topology = grid.topology_revision();
    const auto serial   = grid.occupancy_serial();
    const std::array<vec3i, 2> supports{{{3, 127, 3}, {-1, -1, -1}}};
    auto edit = grid.begin_edit();
    REQUIRE(edit);
    for (const auto support : supports) {
        REQUIRE(edit->read_matter(support));
        CHECK(edit->read_matter(support)->is_empty());
        REQUIRE(edit->set_voxel(support, color_ids::gray[8]));
        CHECK(edit->read_matter(support) == voxel{color_ids::gray[8]});
        REQUIRE(edit->set_cover(support + vec3i{0, 1, 0}, 3));
        CHECK(edit->cover_at(support + vec3i{0, 1, 0}) == 3);
        CHECK(grid.cover_at(support + vec3i{0, 1, 0}) == 0);
    }
    CHECK(grid.chunk_count() == 0);
    CHECK(grid.occupancy_serial() == serial);
    const auto result = edit->commit();
    REQUIRE(result);
    CHECK(result->voxels == 2);
    CHECK(result->chunks == 2);
    CHECK(result->cover_cells == 2);
    CHECK(grid.topology_revision() == topology + 1);
    CHECK(grid.find_chunk({0, 2, 0}) == nullptr);
    CHECK(grid.find_chunk({-1, 0, -1}) == nullptr);
    const grid_voxels physics{grid};
    for (const auto support : supports) {
        const vec3i occupied = support + vec3i{0, 1, 0};
        CHECK(grid.cover_at(occupied) == 3);
        REQUIRE(grid.cell_at(occupied));
        CHECK(grid.cell_at(occupied)->kind == occupant_kind::grass);
        CHECK(physics.solid_at(support));
        CHECK_FALSE(physics.solid_at(occupied));
        const auto* held = grid.find_chunk({support.x >> 6, support.y >> 6, support.z >> 6});
        REQUIRE(held != nullptr);
        CHECK(held->get_volume()->cover_payload().empty());
    }
}

TEST_CASE(
    "mixed world edits abort both new terrain and private cover writes",
    "[world][transaction][cover]"
) {
    transaction_world stand;
    REQUIRE(stand.grid.plant_cover({3, 1, 3}, 1));
    const auto cover_revision   = stand.grid.read_cover({0, 0, 0}).revision();
    const auto terrain_revision = stand.revision({0, 0, 0});
    const auto topology         = stand.grid.topology_revision();
    const auto serial           = stand.grid.occupancy_serial();
    const auto roots =
        ::vw::content::model_diagnostics::inspect(stand.w.system<model_system>().store())
            .live_roots;
    {
        auto edit = stand.grid.begin_edit();
        REQUIRE(edit);
        REQUIRE(edit->set_cover({3, 1, 3}, 2));
        REQUIRE(edit->set_voxel({4, 65, 3}, color_ids::gray[8]));
        REQUIRE(edit->set_cover({4, 66, 3}, 3));
        CHECK(edit->cover_at({3, 1, 3}) == 2);
        CHECK(edit->cover_at({4, 66, 3}) == 3);
        CHECK(stand.grid.cover_at({3, 1, 3}) == 1);
        CHECK(stand.grid.cover_at({4, 66, 3}) == 0);
    }
    CHECK(stand.grid.cover_at({3, 1, 3}) == 1);
    CHECK(stand.grid.cover_at({4, 66, 3}) == 0);
    CHECK(stand.grid.read_cover({0, 0, 0}).revision() == cover_revision);
    CHECK(stand.revision({0, 0, 0}) == terrain_revision);
    CHECK(stand.grid.find_chunk({0, 1, 0}) == nullptr);
    CHECK(stand.grid.topology_revision() == topology);
    CHECK(stand.grid.occupancy_serial() == serial);
    CHECK(
        ::vw::content::model_diagnostics::inspect(stand.w.system<model_system>().store())
            .live_roots == roots
    );
    CHECK(
        ::vw::content::model_diagnostics::inspect(stand.w.system<model_system>().store())
            .active_sessions == 0
    );
}

TEST_CASE(
    "invalid cover poisons a mixed world edit without publishing accepted writes",
    "[world][transaction][cover]"
) {
    transaction_world stand;
    REQUIRE(stand.grid.plant_cover({3, 1, 3}, 1));
    const auto revision = stand.grid.read_cover({0, 0, 0}).revision();
    const auto serial   = stand.grid.occupancy_serial();
    auto edit           = stand.grid.begin_edit();
    REQUIRE(edit);
    REQUIRE(edit->set_cover({3, 1, 3}, 2));
    REQUIRE(edit->set_voxel({4, 65, 3}, color_ids::gray[8]));
    REQUIRE(edit->set_cover({4, 66, 3}, 255).error() == world_edit_error::invalid_cover);
    CHECK(edit->set_cover({3, 1, 3}, 3).error() == world_edit_error::invalid_cover);
    CHECK(edit->commit().error() == world_edit_error::invalid_cover);
    CHECK(stand.grid.cover_at({3, 1, 3}) == 1);
    CHECK(stand.grid.read_cover({0, 0, 0}).revision() == revision);
    CHECK(stand.grid.find_chunk({0, 1, 0}) == nullptr);
    CHECK(stand.grid.occupancy_serial() == serial);
}

TEST_CASE(
    "mixed cover reads detect external changes even without occupancy events",
    "[world][transaction][cover]"
) {
    transaction_world stand;
    REQUIRE(stand.grid.plant_cover({3, 1, 3}, 1));
    const auto serial = stand.grid.occupancy_serial();
    auto edit         = stand.grid.begin_edit();
    REQUIRE(edit);
    REQUIRE(edit->cover_at({3, 1, 3}) == 1);
    REQUIRE(edit->set_voxel({4, 65, 3}, color_ids::gray[8]));
    REQUIRE(stand.grid.plant_cover({3, 1, 3}, 2));
    CHECK(stand.grid.occupancy_serial() == serial);
    CHECK(edit->commit().error() == world_edit_error::stale);
    CHECK(stand.grid.cover_at({3, 1, 3}) == 2);
    CHECK(stand.grid.find_chunk({0, 1, 0}) == nullptr);
    CHECK(stand.grid.occupancy_serial() == serial);
}

TEST_CASE(
    "cover reads detect erase and reinsert of an otherwise identical support chunk",
    "[world][transaction][cover]"
) {
    transaction_world stand;
    REQUIRE(stand.grid.plant_cover({3, 1, 3}, 1));
    const auto revision = stand.grid.read_cover({0, 0, 0}).revision();
    auto edit           = stand.grid.begin_edit();
    REQUIRE(edit);
    REQUIRE(edit->cover_at({3, 1, 3}) == 1);
    stand.grid.clear_cell({3, 1, 3});
    REQUIRE(stand.grid.plant_cover({3, 1, 3}, 1));
    CHECK(stand.grid.read_cover({0, 0, 0}).revision() != revision);
    CHECK(edit->commit().error() == world_edit_error::stale);
    CHECK(stand.grid.cover_at({3, 1, 3}) == 1);
}

TEST_CASE(
    "cover transaction net noops retain flora and terrain revisions", "[world][transaction][cover]"
) {
    transaction_world stand;
    REQUIRE(stand.grid.plant_cover({3, 1, 3}, 1));
    const auto cover_revision   = stand.grid.read_cover({0, 0, 0}).revision();
    const auto look_revision    = stand.grid.read_cover({0, 0, 0}).look_revision();
    const auto terrain_revision = stand.revision({0, 0, 0});
    const auto serial           = stand.grid.occupancy_serial();
    auto edit                   = stand.grid.begin_edit();
    REQUIRE(edit);
    REQUIRE(edit->set_cover({3, 1, 3}, 2));
    REQUIRE(edit->set_cover({3, 1, 3}, 0));
    REQUIRE(edit->set_cover({3, 1, 3}, 1));
    REQUIRE(edit->set_cover({4, 1, 3}, 0));
    CHECK(edit->cover_at({3, 1, 3}) == 1);
    const auto result = edit->commit();
    REQUIRE(result);
    CHECK(result->cover_cells == 0);
    CHECK(result->voxels == 0);
    CHECK(result->chunks == 0);
    CHECK(stand.grid.read_cover({0, 0, 0}).revision() == cover_revision);
    CHECK(stand.grid.read_cover({0, 0, 0}).look_revision() == look_revision);
    CHECK(stand.revision({0, 0, 0}) == terrain_revision);
    CHECK(stand.grid.occupancy_serial() == serial);
}

TEST_CASE(
    "cover-only transactions publish final changed cells without terrain work",
    "[world][transaction][cover]"
) {
    transaction_world stand;
    REQUIRE(stand.grid.plant_cover({3, 1, 3}, 1));
    REQUIRE(stand.grid.plant_cover({4, 1, 3}, 1));
    const auto terrain_revision = stand.revision({0, 0, 0});
    const auto cover_revision   = stand.grid.read_cover({0, 0, 0}).revision();
    const auto serial           = stand.grid.occupancy_serial();
    auto edit                   = stand.grid.begin_edit();
    REQUIRE(edit);
    REQUIRE(edit->set_cover({3, 1, 3}, 2));
    REQUIRE(edit->set_cover({4, 1, 3}, 0));
    REQUIRE(edit->set_cover({5, 1, 3}, 3));
    const auto result = edit->commit();
    REQUIRE(result);
    CHECK(result->cover_cells == 3);
    CHECK(result->voxels == 0);
    CHECK(result->states == 0);
    CHECK(result->chunks == 0);
    CHECK(stand.grid.cover_at({3, 1, 3}) == 2);
    CHECK(stand.grid.cover_at({4, 1, 3}) == 0);
    CHECK(stand.grid.cover_at({5, 1, 3}) == 3);
    CHECK(stand.grid.read_cover({0, 0, 0}).revision() != cover_revision);
    CHECK(stand.revision({0, 0, 0}) == terrain_revision);
    CHECK(stand.grid.occupancy_serial() == serial);
    CHECK(
        ::vw::content::model_diagnostics::inspect(stand.w.system<model_system>().store())
            .active_sessions == 0
    );
}

TEST_CASE(
    "mixed terrain changes and net noops preserve the final cover contract",
    "[world][transaction][cover]"
) {
    transaction_world stand;
    REQUIRE(stand.grid.plant_cover({3, 1, 3}, 1));
    REQUIRE(stand.grid.plant_cover({4, 1, 3}, 1));
    REQUIRE(stand.grid.plant_cover({5, 1, 3}, 1));
    auto edit = stand.grid.begin_edit();
    REQUIRE(edit);
    REQUIRE(edit->set_voxel({3, 0, 3}, color_ids::air));
    REQUIRE(edit->set_voxel({3, 0, 3}, color_ids::brown[4]));
    REQUIRE(edit->set_voxel({4, 0, 3}, color_ids::air));
    REQUIRE(edit->set_voxel({5, 0, 3}, color_ids::gray[8]));
    REQUIRE(edit->set_cover({5, 1, 3}, 2));
    const auto result = edit->commit();
    REQUIRE(result);
    CHECK(result->cover_cells == 2);
    CHECK(result->voxels == 2);
    CHECK(stand.grid.cover_at({3, 1, 3}) == 1);
    CHECK(stand.grid.cover_at({4, 1, 3}) == 0);
    CHECK(stand.grid.cover_at({5, 1, 3}) == 2);
}

TEST_CASE(
    "mixed cover writes respect fixture reservations and explicit carve removal",
    "[world][transaction][cover]"
) {
    transaction_world stand;
    const entity fixture = stand.fixture({3, 1, 3});
    const auto bodies    = stand.w.system<physics_system>().space().body_count();
    auto failed          = stand.grid.begin_edit();
    REQUIRE(failed);
    REQUIRE(failed->set_cover({4, 1, 3}, 1));
    REQUIRE(failed->set_cover({3, 1, 3}, 1).error() == world_edit_error::occupied);
    CHECK(failed->commit().error() == world_edit_error::occupied);
    CHECK(stand.grid.cover_at({4, 1, 3}) == 0);
    CHECK(stand.grid.fixture_at({3, 1, 3}) == fixture);
    CHECK(stand.w.system<physics_system>().space().body_count() == bodies);
    auto edit = stand.grid.begin_edit();
    REQUIRE(edit);
    REQUIRE(edit->carve({3, 1, 3}, {3, 1, 3}) == 0);
    REQUIRE(edit->set_cover({3, 1, 3}, 2));
    REQUIRE(edit->cover_at({3, 1, 3}) == 2);
    const auto result = edit->commit();
    REQUIRE(result);
    CHECK(result->cover_cells == 1);
    CHECK(stand.grid.cover_at({3, 1, 3}) == 2);
    CHECK_FALSE(stand.grid.fixture_at({3, 1, 3}).is_valid());
    CHECK(stand.w.system<physics_system>().space().body_count() == bodies - 1);
    CHECK(std::ranges::contains(stand.grid.take_broken_fixtures(), fixture));
}

TEST_CASE(
    "mixed cover gateways reject unknown unsupported occupied and minimum cells",
    "[world][transaction][cover]"
) {
    transaction_world stand;
    SECTION("unknown column") {
        auto edit = stand.grid.begin_edit();
        REQUIRE(edit);
        CHECK(edit->set_cover({128, 1, 3}, 1).error() == world_edit_error::unknown_column);
        CHECK(edit->commit().error() == world_edit_error::unknown_column);
    }
    SECTION("missing support") {
        auto edit = stand.grid.begin_edit();
        REQUIRE(edit);
        CHECK(edit->set_cover({3, 2, 3}, 1).error() == world_edit_error::no_support);
        CHECK(edit->commit().error() == world_edit_error::no_support);
    }
    SECTION("occupied terrain") {
        auto edit = stand.grid.begin_edit();
        REQUIRE(edit);
        CHECK(edit->set_cover({3, 0, 3}, 1).error() == world_edit_error::occupied);
        CHECK(edit->commit().error() == world_edit_error::occupied);
    }
    SECTION("lowest cell has no support") {
        auto edit = stand.grid.begin_edit();
        REQUIRE(edit);
        CHECK(
            edit->set_cover({3, std::numeric_limits<int32>::min(), 3}, 1).error() ==
            world_edit_error::no_support
        );
        CHECK(edit->commit().error() == world_edit_error::no_support);
    }
    SECTION("closed handle") {
        world_edit_transaction edit;
        CHECK(edit.set_cover({}, 1).error() == world_edit_error::closed);
        CHECK(edit.cover_at({}).error() == world_edit_error::closed);
        CHECK(edit.read_matter({}).error() == world_edit_error::closed);
    }
}

TEST_CASE(
    "materialization callbacks observe final cover with every new terrain root",
    "[world][transaction][cover]"
) {
    world w;
    world_grid grid{w, 8};
    materialization_report report;
    report.cover_form = 2;
    w.add_system<materialization_observer>(tick_stage::react, grid, report);
    grid.register_column({0, 0}, {});
    grid.register_column({1, 0}, {});
    w.watch_edits<model_component>(
        {.owner = &w.system<materialization_observer>(), .invoke = +[](void* observer, entity ent) {
             static_cast<materialization_observer*>(observer)->observe_edit(ent);
         }}
    );
    report.active = true;
    auto edit     = grid.begin_edit();
    REQUIRE(edit);
    for (const auto cell : report.cells) {
        REQUIRE(edit->set_voxel(cell, color_ids::gray[8]));
        REQUIRE(edit->set_cover(cell + vec3i{0, 1, 0}, report.cover_form));
    }
    REQUIRE(edit->commit());
    CHECK(report.notifications == 6);
    CHECK(report.edit_notifications > 0);
    CHECK(report.kinds == 7);
    CHECK(report.coherent);
    report.active = false;
}

TEST_CASE(
    "absent cover dependencies detect an external plant erase ABA", "[world][transaction][cover]"
) {
    transaction_world stand;
    const auto serial = stand.grid.occupancy_serial();
    REQUIRE(stand.grid.read_cover({0, 0, 0}).empty());
    auto edit = stand.grid.begin_edit();
    REQUIRE(edit);
    REQUIRE(edit->cover_at({3, 1, 3}) == 0);
    REQUIRE(edit->set_voxel({4, 65, 3}, color_ids::gray[8]));
    REQUIRE(stand.grid.plant_cover({3, 1, 3}, 1));
    stand.grid.clear_cell({3, 1, 3});
    REQUIRE(stand.grid.read_cover({0, 0, 0}).empty());
    CHECK(stand.grid.occupancy_serial() == serial);
    CHECK(edit->commit().error() == world_edit_error::stale);
    CHECK(stand.grid.find_chunk({0, 1, 0}) == nullptr);
    CHECK(stand.grid.cover_at({3, 1, 3}) == 0);
}

TEST_CASE(
    "restored support does not invalidate an explicit cover change", "[world][transaction][cover]"
) {
    transaction_world stand;
    REQUIRE(stand.grid.plant_cover({3, 1, 3}, 1));
    const auto terrain_revision = stand.revision({0, 0, 0});
    const auto look_revision    = stand.grid.read_cover({0, 0, 0}).look_revision();
    const auto serial           = stand.grid.occupancy_serial();
    auto edit                   = stand.grid.begin_edit();
    REQUIRE(edit);
    REQUIRE(edit->set_cover({3, 1, 3}, 2));
    REQUIRE(edit->set_voxel({3, 0, 3}, color_ids::gray[8]));
    REQUIRE(edit->set_voxel({3, 0, 3}, color_ids::brown[4]));
    CHECK(edit->cover_at({3, 1, 3}) == 2);
    const auto result = edit->commit();
    REQUIRE(result);
    CHECK(result->voxels == 0);
    CHECK(result->chunks == 0);
    CHECK(result->cover_cells == 1);
    CHECK(stand.grid.cover_at({3, 1, 3}) == 2);
    CHECK(stand.grid.read_cover({0, 0, 0}).look_revision() == look_revision);
    CHECK(stand.revision({0, 0, 0}) == terrain_revision);
    CHECK(stand.grid.occupancy_serial() == serial);
}

TEST_CASE(
    "large mixed cover batches merge support chunks without duplicate entries",
    "[world][transaction][cover]"
) {
    transaction_world stand;
    const auto form_at = [](int32 x, int32 z) -> uint8 {
        return static_cast<uint8>(1 + ((x + z) % 3));
    };
    auto plant = stand.grid.begin_edit();
    REQUIRE(plant);
    for (int32 z = 0; z < 32; ++z) {
        for (int32 x = 0; x < 128; ++x) {
            REQUIRE(plant->set_cover({x, 1, z}, form_at(x, z)));
        }
    }
    const auto planted = plant->commit();
    REQUIRE(planted);
    CHECK(planted->cover_cells == 4096);
    CHECK(planted->chunks == 0);
    CHECK(stand.grid.read_cover({0, 0, 0}).size() == 2048);
    CHECK(stand.grid.read_cover({1, 0, 0}).size() == 2048);
    const std::array<uint64, 2> revisions{
        stand.grid.read_cover({0, 0, 0}).revision(), stand.grid.read_cover({1, 0, 0}).revision()
    };
    auto unchanged = stand.grid.begin_edit();
    REQUIRE(unchanged);
    for (int32 z = 0; z < 32; ++z) {
        for (int32 x = 0; x < 128; ++x) {
            REQUIRE(unchanged->set_cover({x, 1, z}, form_at(x, z)));
            CHECK(unchanged->cover_at({x, 1, z}) == form_at(x, z));
        }
    }
    REQUIRE(unchanged->commit()->cover_cells == 0);
    CHECK(stand.grid.read_cover({0, 0, 0}).revision() == revisions[0]);
    CHECK(stand.grid.read_cover({1, 0, 0}).revision() == revisions[1]);
    auto replace = stand.grid.begin_edit();
    REQUIRE(replace);
    REQUIRE(replace->set_voxel({0, 0, 0}, color_ids::gray[8]));
    REQUIRE(replace->set_voxel({1, 1, 0}, color_ids::gray[8]));
    const auto replaced = replace->commit();
    REQUIRE(replaced);
    CHECK(replaced->cover_cells == 2);
    CHECK(replaced->voxels == 2);
    CHECK(stand.grid.read_cover({0, 0, 0}).size() == 2046);
    CHECK(stand.grid.read_cover({1, 0, 0}).size() == 2048);
    CHECK(stand.grid.read_cover({1, 0, 0}).revision() == revisions[1]);
    for (int32 z = 0; z < 32; ++z) {
        for (int32 x = 0; x < 128; ++x) {
            CHECK(stand.grid.cover_at({x, 1, z}) == ((z == 0 && x < 2) ? 0 : form_at(x, z)));
        }
    }
}

TEST_CASE(
    "later final terrain writes invalidate explicit cover while restored air preserves it",
    "[world][transaction][cover]"
) {
    transaction_world stand;
    REQUIRE(stand.grid.plant_cover({3, 1, 3}, 1));
    const auto terrain_revision = stand.revision({0, 0, 0});
    const auto serial           = stand.grid.occupancy_serial();
    auto edit                   = stand.grid.begin_edit();
    REQUIRE(edit);
    REQUIRE(edit->set_cover({3, 1, 3}, 2));
    uint8 expected_cover   = 0;
    uint32 expected_voxels = 1;
    SECTION("final support color change") {
        REQUIRE(edit->set_voxel({3, 0, 3}, color_ids::gray[8]));
    }
    SECTION("final occupied cell is terrain") {
        REQUIRE(edit->set_voxel({3, 1, 3}, color_ids::gray[8]));
    }
    SECTION("restoring occupied air keeps the explicit cover") {
        REQUIRE(edit->set_voxel({3, 1, 3}, color_ids::gray[8]));
        CHECK(edit->cover_at({3, 1, 3}) == 0);
        REQUIRE(edit->set_voxel({3, 1, 3}, color_ids::air));
        expected_cover  = 2;
        expected_voxels = 0;
    }
    CHECK(edit->cover_at({3, 1, 3}) == expected_cover);
    const auto result = edit->commit();
    REQUIRE(result);
    CHECK(result->cover_cells == 1);
    CHECK(result->voxels == expected_voxels);
    CHECK(result->chunks == expected_voxels);
    CHECK(stand.grid.cover_at({3, 1, 3}) == expected_cover);
    if (expected_voxels == 0) {
        CHECK(stand.revision({0, 0, 0}) == terrain_revision);
        CHECK(stand.grid.occupancy_serial() == serial);
    }
}

TEST_CASE(
    "world cover dependencies conservatively reject unrelated external cover mutations",
    "[world][transaction][cover]"
) {
    transaction_world stand;
    const auto serial = stand.grid.occupancy_serial();
    auto edit         = stand.grid.begin_edit();
    REQUIRE(edit);
    REQUIRE(edit->cover_at({3, 1, 3}) == 0);
    REQUIRE(edit->set_cover({4, 1, 3}, 1));
    REQUIRE(stand.grid.plant_cover({66, 1, 3}, 2));
    CHECK(stand.grid.occupancy_serial() == serial);
    CHECK(edit->commit().error() == world_edit_error::stale);
    CHECK(stand.grid.cover_at({4, 1, 3}) == 0);
    CHECK(stand.grid.cover_at({66, 1, 3}) == 2);
}

TEST_CASE(
    "replanting the same cover preserves its revision while publishing new support color",
    "[world][transaction][cover]"
) {
    transaction_world stand;
    REQUIRE(stand.grid.plant_cover({3, 1, 3}, 1));
    const auto* held          = stand.grid.find_chunk({0, 0, 0});
    const auto identity       = held->get_model().id();
    const auto revision       = held->get_model().read()->revision();
    const auto cover_revision = stand.grid.read_cover({0, 0, 0}).revision();
    const auto look_revision  = stand.grid.read_cover({0, 0, 0}).look_revision();
    auto captured             = stand.w.system<model_system>().capture(held->get_entity());
    REQUIRE(captured);
    auto edit = stand.grid.begin_edit();
    REQUIRE(edit);
    REQUIRE(edit->set_voxel({3, 0, 3}, color_ids::gray[8]));
    REQUIRE(edit->set_cover({3, 1, 3}, 1));
    REQUIRE(edit->cover_at({3, 1, 3}) == 1);
    CHECK(stand.matter_at({3, 0, 3}) == voxel{color_ids::brown[4]});
    const auto result = edit->commit();
    REQUIRE(result);
    CHECK(result->voxels == 1);
    CHECK(result->chunks == 1);
    CHECK(result->cover_cells == 0);
    CHECK(stand.grid.read_cover({0, 0, 0}).revision() == cover_revision);
    CHECK(stand.grid.read_cover({0, 0, 0}).look_revision() != look_revision);
    CHECK(held->get_model().id() == identity);
    CHECK(held->get_model().read()->revision() == revision + 1);
    CHECK(held->get_voxel({3, 0, 3}) == voxel{color_ids::gray[8]});
    CHECK(captured->read().voxel_at({3, 0, 3}) == voxel{color_ids::brown[4]});
    const auto occupied = stand.grid.cell_at({3, 1, 3});
    REQUIRE(occupied);
    CHECK(occupied->kind == occupant_kind::grass);
    CHECK(occupied->form == 1);
    CHECK(occupied->look == color_ids::gray[8]);
}

TEST_CASE(
    "distant terrain changes leave cover look revisions unchanged in the same support chunk",
    "[world][transaction][cover]"
) {
    transaction_world stand;
    REQUIRE(stand.grid.plant_cover({3, 1, 3}, 1));
    const auto* held          = stand.grid.find_chunk({0, 0, 0});
    const auto identity       = held->get_model().id();
    const auto revision       = held->get_model().read()->revision();
    const auto cover_revision = stand.grid.read_cover({0, 0, 0}).revision();
    const auto look_revision  = stand.grid.read_cover({0, 0, 0}).look_revision();
    auto edit                 = stand.grid.begin_edit();
    REQUIRE(edit);
    REQUIRE(edit->set_voxel({60, 0, 60}, color_ids::gray[8]));
    const auto result = edit->commit();
    REQUIRE(result);
    CHECK(result->voxels == 1);
    CHECK(result->chunks == 1);
    CHECK(result->cover_cells == 0);
    CHECK(held->get_model().id() == identity);
    CHECK(held->get_model().read()->revision() == revision + 1);
    CHECK(held->get_voxel({60, 0, 60}) == voxel{color_ids::gray[8]});
    CHECK(stand.grid.read_cover({0, 0, 0}).revision() == cover_revision);
    CHECK(stand.grid.read_cover({0, 0, 0}).look_revision() == look_revision);
    const auto occupied = stand.grid.cell_at({3, 1, 3});
    REQUIRE(occupied);
    CHECK(occupied->kind == occupant_kind::grass);
    CHECK(occupied->form == 1);
    CHECK(occupied->look == color_ids::brown[4]);
}
