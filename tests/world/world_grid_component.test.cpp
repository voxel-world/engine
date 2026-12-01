#include <catch2/catch_test_macros.hpp>

import std;
import vw.core;
import vw.world.content;
import vw.world;

using namespace vw;
using namespace vw::ecs;

namespace {

auto make_model(
    world& w
) -> entity {
    auto model = vw::content::model_draft::create({4, 6, 8});
    model->fill(color_ids::green[4]).value();
    const entity ent = w.create().with<transform_component>().with<model_component>().get_entity();
    w.system<model_system>().replace_content(ent, std::move(*model)).value();
    return ent;
}

auto require_grid_publication(
    world& w, entity ent
) -> void {
    w.update(0.0F);
    w.system<model_system>().refresh_bounds();
    REQUIRE(std::ranges::contains(w.changed<world_grid_component>(), ent));
    REQUIRE(std::ranges::contains(w.changed<model_component>(), ent));
    REQUIRE(w.registry().requested<world_grid_component>().empty());
}

}  // namespace

TEST_CASE(
    "grid chunk binds its private volume and managed owner explicitly",
    "[world][world_grid_component]"
) {
    world w;
    world_grid grid{w};
    auto model = vw::content::model_draft::create({64, 64, 64});
    model->set_voxel({1, 0, 1}, color_ids::brown[4]).value();
    const auto volume = std::make_shared<vw::content::chunk_volume>(
        w.system<vw::ecs::model_system>().publish_static(std::move(*model)).value()
    );
    static_cast<void>(grid.place_chunk({0, 0, 0}, volume));
    const auto* placed = grid.get_chunk({0, 0, 0});
    REQUIRE(placed != nullptr);
    const entity ent = placed->get_entity();
    REQUIRE(ent.is_valid());
    REQUIRE(w.get<world_grid_component>(ent).volume == placed->get_volume());
    REQUIRE(placed->get_volume() != volume);
    REQUIRE(w.get<model_component>(ent).handle == placed->get_model());
    REQUIRE(placed->get_model().valid());
    REQUIRE_FALSE(w.system<model_system>().store().validate_static(placed->get_model()));
    REQUIRE_FALSE(placed->get_model() == volume->voxel_resource());
    w.step();
    REQUIRE(w.get<model_bounds_component>(ent).valid);
}

TEST_CASE(
    "ordinary visual models have no grid binding", "[world][world_grid_component]"
) {
    world w;
    const entity ent = make_model(w);
    w.step();
    REQUIRE_FALSE(w.has<world_grid_component>(ent));
}

TEST_CASE(
    "late grid add edit clear and remove publish model changes", "[world][world_grid_component]"
) {
    world w;
    const entity ent = make_model(w);
    w.step();
    w.update(0.0F);
    const auto model    = w.get<model_component>(ent).handle;
    const auto identity = model.id();
    const auto first    = std::make_shared<vw::content::chunk_volume>(model);
    const auto second   = std::make_shared<vw::content::chunk_volume>(model);

    w.modify(ent).with(world_grid_component{first});
    require_grid_publication(w, ent);
    REQUIRE(w.get<model_component>(ent).handle == model);
    REQUIRE(w.get<model_component>(ent).handle.id() == identity);

    w.edit<world_grid_component>(ent).volume = second;
    require_grid_publication(w, ent);
    REQUIRE(w.get<world_grid_component>(ent).volume == second);
    REQUIRE(w.get<model_component>(ent).handle.id() == identity);

    w.edit<world_grid_component>(ent).volume.reset();
    require_grid_publication(w, ent);
    REQUIRE_FALSE(w.get<world_grid_component>(ent).volume);
    REQUIRE(w.get<model_component>(ent).handle == model);

    w.modify(ent).without<world_grid_component>();
    require_grid_publication(w, ent);
    REQUIRE_FALSE(w.has<world_grid_component>(ent));
    REQUIRE(w.get<model_component>(ent).handle == model);
}

TEST_CASE(
    "grid binding does not replace a model pointer", "[world][world_grid_component]"
) {
    world w;
    const entity ent    = make_model(w);
    const auto original = w.get<model_component>(ent).handle;
    auto other =
        w.system<model_system>()
            .publish_static(vw::content::model_draft::create({8, 8, 8}).value())
            .value();
    const auto volume = std::make_shared<vw::content::chunk_volume>(other);
    w.modify(ent).with(world_grid_component{volume});
    w.system<model_system>().refresh_bounds();
    REQUIRE(w.get<model_component>(ent).handle == original);
    REQUIRE(w.get<world_grid_component>(ent).volume == volume);

    w.modify(ent).without<world_grid_component>();
    w.system<model_system>().assign_static(ent, other).value();
    w.system<model_system>().refresh_bounds();
    REQUIRE_FALSE(w.has<world_grid_component>(ent));
    REQUIRE(w.get<model_component>(ent).handle == other);
}

TEST_CASE(
    "grid components may precede explicit model binding", "[world][world_grid_component]"
) {
    world w;
    const auto model =
        w.system<model_system>()
            .publish_static(vw::content::model_draft::create({4, 4, 4}).value())
            .value();
    const auto volume = std::make_shared<vw::content::chunk_volume>(model);
    const entity ent =
        w.create().with<transform_component>().with(world_grid_component{volume}).get_entity();
    w.step();
    REQUIRE_FALSE(w.has<model_component>(ent));
    w.modify(ent).with<model_component>();
    w.system<model_system>().assign_static(ent, model).value();
    w.system<model_system>().refresh_bounds();
    REQUIRE(w.get<model_component>(ent).handle == volume->voxel_resource());
    REQUIRE(w.get<model_bounds_component>(ent).valid);
}
