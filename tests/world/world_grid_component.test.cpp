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
    auto model = w.resource<vw::content::model_registry>().create_unnamed(4, 6, 8);
    model->fill(voxels::green[4]);
    const entity ent = w.create().with<transform_component>().with<model_component>().get_entity();
    w.edit<model_component>(ent).set_model(std::move(model));
    return ent;
}

auto require_grid_publication(
    world& w, entity ent
) -> void {
    w.clear_changed();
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
    auto model = w.resource<vw::content::model_registry>().create_unnamed(64, 64, 64);
    model->set_voxel(1, 0, 1, voxels::brown[4]);
    const auto volume = std::make_shared<vw::content::chunk_volume>(model);
    static_cast<void>(grid.place_chunk({0, 0, 0}, volume));
    const auto* placed = grid.get_chunk({0, 0, 0});
    REQUIRE(placed != nullptr);
    const entity ent = placed->get_entity();
    REQUIRE(ent.is_valid());
    REQUIRE(w.get<world_grid_component>(ent).volume == placed->get_volume());
    REQUIRE(placed->get_volume() != volume);
    REQUIRE(w.get<model_component>(ent).resource == placed->get_model());
    REQUIRE(placed->get_model().managed());
    REQUIRE(placed->get_model().reference().kind == vw::content::model_kind::dynamic_instance);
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
    w.clear_changed();
    const auto model    = w.get<model_component>(ent).resource;
    const auto identity = model.identity();
    const auto first    = std::make_shared<vw::content::chunk_volume>(model);
    const auto second   = std::make_shared<vw::content::chunk_volume>(model);

    w.modify(ent).with(world_grid_component{first});
    require_grid_publication(w, ent);
    REQUIRE(w.get<model_component>(ent).resource == model);
    REQUIRE(w.get<model_component>(ent).get_identity() == identity);

    w.edit<world_grid_component>(ent).volume = second;
    require_grid_publication(w, ent);
    REQUIRE(w.get<world_grid_component>(ent).volume == second);
    REQUIRE(w.get<model_component>(ent).get_identity() == identity);

    w.edit<world_grid_component>(ent).volume.reset();
    require_grid_publication(w, ent);
    REQUIRE_FALSE(w.get<world_grid_component>(ent).volume);
    REQUIRE(w.get<model_component>(ent).resource == model);

    w.modify(ent).without<world_grid_component>();
    require_grid_publication(w, ent);
    REQUIRE_FALSE(w.has<world_grid_component>(ent));
    REQUIRE(w.get<model_component>(ent).resource == model);
}

TEST_CASE(
    "grid binding does not replace a model pointer", "[world][world_grid_component]"
) {
    world w;
    const entity ent    = make_model(w);
    const auto original = w.get<model_component>(ent).resource;
    auto other          = w.resource<vw::content::model_registry>().create_unnamed(8, 8, 8);
    const auto volume   = std::make_shared<vw::content::chunk_volume>(other);
    w.modify(ent).with(world_grid_component{volume});
    w.system<model_system>().refresh_bounds();
    REQUIRE(w.get<model_component>(ent).resource == original);
    REQUIRE(w.get<world_grid_component>(ent).volume == volume);

    w.modify(ent).without<world_grid_component>();
    w.edit<model_component>(ent).set_model(other);
    w.system<model_system>().refresh_bounds();
    REQUIRE_FALSE(w.has<world_grid_component>(ent));
    REQUIRE(w.get<model_component>(ent).resource == vw::content::legacy_model_resource(other));
}

TEST_CASE(
    "grid components may precede explicit model binding", "[world][world_grid_component]"
) {
    world w;
    auto model        = w.resource<vw::content::model_registry>().create_unnamed(4, 4, 4);
    const auto volume = std::make_shared<vw::content::chunk_volume>(model);
    const entity ent =
        w.create().with<transform_component>().with(world_grid_component{volume}).get_entity();
    w.step();
    REQUIRE_FALSE(w.has<model_component>(ent));
    w.modify(ent).with<model_component>();
    w.edit<model_component>(ent).set_model(volume->voxel_resource());
    w.system<model_system>().refresh_bounds();
    REQUIRE(w.get<model_component>(ent).resource == volume->voxel_resource());
    REQUIRE(w.get<model_bounds_component>(ent).valid);
}
