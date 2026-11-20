#include <catch2/catch_test_macros.hpp>

import std;
import vw.core;
import vw.world.content;
import vw.world;

using namespace vw;
using namespace vw::ecs;

TEST_CASE(
    "revealing an initially hidden managed model requests its unchanged mesh",
    "[world][model_gateway][model_runtime]"
) {
    for (const bool editable : {false, true}) {
        world w;
        auto& models = w.system<model_system>();
        auto built   = models.store().create_builder({4, 4, 4});
        REQUIRE(built);
        REQUIRE(built->fill(color_id{7}));
        const entity ent = w.create().with<transform_component>().get_entity();
        if (editable) {
            auto owner = models.store().create_dynamic(std::move(*built));
            REQUIRE(owner);
            REQUIRE(models.adopt(ent, models.store(), std::move(*owner)));
        } else {
            auto resource = models.publish_static(std::move(*built));
            REQUIRE(resource);
            REQUIRE(models.assign_static(ent, *resource));
        }
        w.edit<model_component>(ent).visible = false;
        w.step();
        REQUIRE_FALSE(w.get<model_bounds_component>(ent).valid);
        const auto identity = models.resource(ent).identity();
        w.update(0.0F);

        w.edit<model_component>(ent).visible = true;
        models.refresh_bounds();

        CHECK(models.resource(ent).identity() == identity);
        CHECK(w.get<model_bounds_component>(ent).valid);
        CHECK(std::ranges::contains(w.changed<model_component>(), ent));
        w.update(0.0F);
        REQUIRE(std::ranges::contains(w.changed<model_component>(), ent));
        w.update(0.0F);
        REQUIRE_FALSE(std::ranges::contains(w.changed<model_component>(), ent));
        w.edit<model_component>(ent).visible = false;
        models.refresh_bounds();
        CHECK_FALSE(w.get<model_bounds_component>(ent).valid);
        CHECK_FALSE(std::ranges::contains(w.changed<model_component>(), ent));
    }
}

TEST_CASE(
    "model gateways invalidate shared holders before late bounds refresh", "[world][model_gateway]"
) {
    world w;
    auto resource = vw::content::create_model_resource(
        w.resource<vw::content::model_registry>(), vec3i{8, 8, 8}
    );
    resource.edit().fill(color_id{7});
    const auto first  = w.create().with<transform_component>().get_entity();
    const auto second = w.create().with<transform_component>().get_entity();
    auto& models      = w.system<model_system>();
    REQUIRE(models.bind(first, resource));
    REQUIRE(models.bind(second, resource));
    w.step();
    const auto revision = w.get<model_bounds_component>(second).revision;
    REQUIRE(models.edit(first, [&](auto& edit) {
        edit.set_pivot({2.0F, 3.0F, 4.0F});
        edit.set_voxel(1, 1, 1, color_id{9});
    }));
    models.refresh_bounds();
    REQUIRE(w.get<model_bounds_component>(second).revision > revision);
    REQUIRE(models.read(second).get_color(1, 1, 1) == color_id{9});
    REQUIRE(models.resource(second) == resource);
    const auto voxel_revision        = resource.identity();
    const auto state_bounds_revision = w.get<model_bounds_component>(second).revision;
    w.update(0.0F);
    REQUIRE(models.edit(first, [](auto& edit) { edit.set_state(1, 1, 1, voxel_state{5}); }));
    w.update(0.0F);
    models.refresh_bounds();
    REQUIRE(resource.identity() != voxel_revision);
    REQUIRE(models.read(second).get_state(1, 1, 1) == voxel_state{5});
    REQUIRE(w.get<model_bounds_component>(second).revision > state_bounds_revision);
    auto held        = models.resource(first).snapshot();
    auto replacement = vw::content::create_model_resource(
        w.resource<vw::content::model_registry>(), vec3i{3, 4, 5}
    );
    REQUIRE(models.bind(first, replacement));
    models.remove(second);
    models.refresh_bounds();
    REQUIRE_FALSE(w.has<model_component>(second));
    REQUIRE(models.read(first).size() == vec3i{3, 4, 5});
    REQUIRE(held.read().size() == vec3i{8, 8, 8});
    REQUIRE(held.read().get_color(1, 1, 1) == color_id{9});
    REQUIRE(held.read().get_state(1, 1, 1) == voxel_state{5});
}

TEST_CASE(
    "pivot only gateway edits survive late change reset and refresh shared holders",
    "[world][model_gateway]"
) {
    world w;
    auto resource = vw::content::create_model_resource(
        w.resource<vw::content::model_registry>(), vec3i{4, 6, 8}
    );
    resource.edit().fill(color_id{7});
    const auto first  = w.create().with<transform_component>().get_entity();
    const auto second = w.create().with<transform_component>().get_entity();
    auto& models      = w.system<model_system>();
    REQUIRE(models.bind(first, resource));
    REQUIRE(models.bind(second, resource));
    w.step();
    w.update(0.0F);
    const auto identity        = resource.identity();
    const auto first_revision  = w.get<model_bounds_component>(first).revision;
    const auto second_revision = w.get<model_bounds_component>(second).revision;
    REQUIRE(models.edit(first, [](auto& edit) { edit.set_pivot({1.0F, 2.0F, 3.0F}); }));
    REQUIRE(resource.identity() == identity);
    w.update(0.0F);
    models.refresh_bounds();
    REQUIRE(w.get<model_bounds_component>(first).revision > first_revision);
    REQUIRE(w.get<model_bounds_component>(second).revision > second_revision);
    REQUIRE(w.get<model_bounds_component>(first).tick_bounds.min == vec3f{-2.0F, -3.0F, -4.0F});
    REQUIRE(
        w.get<model_bounds_component>(second).tick_bounds ==
        w.get<model_bounds_component>(first).tick_bounds
    );
    REQUIRE(models.read(second).pivot() == vec3f{1.0F, 2.0F, 3.0F});
}

TEST_CASE(
    "model gateways keep visual bindings through grid metadata transitions",
    "[world][model_gateway]"
) {
    world w;
    auto& registry     = w.resource<vw::content::model_registry>();
    const auto visual  = vw::content::create_model_resource(registry, vec3i{4, 6, 8});
    const auto terrain = vw::content::create_model_resource(registry, vec3i{64, 64, 64});
    auto volume        = std::make_shared<vw::content::chunk_volume>(terrain);
    const auto ent     = w.create().with<transform_component>().get_entity();
    auto& models       = w.system<model_system>();
    REQUIRE(models.bind(ent, visual));
    w.step();
    w.modify(ent).with(world_grid_component{volume});
    models.refresh_bounds();
    REQUIRE(models.resource(ent) == visual);
    REQUIRE(models.read(ent).size() == vec3i{4, 6, 8});
    w.edit<world_grid_component>(ent).volume.reset();
    models.refresh_bounds();
    REQUIRE(models.resource(ent) == visual);
    w.modify(ent).without<world_grid_component>();
    models.refresh_bounds();
    REQUIRE(models.resource(ent) == visual);
    REQUIRE(w.get<model_bounds_component>(ent).valid);
}

TEST_CASE(
    "runtime model bindings share immutable static content", "[world][model_gateway][model_runtime]"
) {
    world w;
    auto& models = w.system<model_system>();
    auto built   = models.store().create_builder({8, 8, 8});
    REQUIRE(built);
    REQUIRE(built->fill(color_id{7}));
    const auto published = models.publish_static(std::move(*built));
    REQUIRE(published);
    const auto first  = w.create().with<transform_component>().get_entity();
    const auto second = w.create().with<transform_component>().get_entity();
    const vw::content::asset_ref source{"models/shared.voxm"};
    REQUIRE(models.assign_static(first, *published, source));
    REQUIRE(models.assign_static(second, *published, source));
    w.step();
    REQUIRE(models.reference(first) == models.reference(second));
    REQUIRE(models.reference(first).kind == vw::content::model_kind::static_asset);
    REQUIRE(models.read(second).get_color(1, 1, 1) == color_id{7});
    bool invoked      = false;
    const auto edited = models.edit(first, [&](auto&) { invoked = true; });
    REQUIRE_FALSE(edited);
    REQUIRE(edited.error() == vw::content::model_error::immutable_model);
    REQUIRE_FALSE(invoked);
    models.remove(first);
    REQUIRE(models.read(second).valid());
    REQUIRE(w.get<model_component>(second).source == source);
}

TEST_CASE(
    "runtime model ownership survives edits and releases on replacement with pending reads",
    "[world][model_gateway][model_runtime]"
) {
    world w;
    auto& models = w.system<model_system>();
    auto& store  = models.store();
    auto built   = store.create_builder({8, 8, 8});
    REQUIRE(built);
    REQUIRE(built->fill(color_id{7}));
    auto created = store.create_dynamic(std::move(*built));
    REQUIRE(created);
    const auto original = created->reference();
    const auto ent      = w.create().with<transform_component>().get_entity();
    const auto other    = w.create().with<transform_component>().get_entity();
    REQUIRE(models.adopt(ent, store, std::move(*created)));
    REQUIRE_FALSE(created->valid());
    REQUIRE(models.reference(ent) == original);
    const auto borrowed       = models.resource(ent);
    const auto copied_binding = models.bind(other, borrowed);
    REQUIRE_FALSE(copied_binding);
    REQUIRE_FALSE(w.has<model_component>(other));
    auto pending = store.acquire_read(original);
    REQUIRE(pending);
    auto snapshot           = borrowed.snapshot();
    const auto old_revision = models.read(ent).revision();
    REQUIRE(models.edit(ent, [](auto& access) {
        access.set_voxel(1, 1, 1, color_id{9});
        access.set_state(1, 1, 1, voxel_state{4});
        access.set_pivot({2.0F, 3.0F, 4.0F});
    }));
    w.update(0.0F);
    models.refresh_bounds();
    REQUIRE(models.reference(ent) == original);
    REQUIRE(models.read(ent).revision() > old_revision);
    REQUIRE(models.read(ent).get_color(1, 1, 1) == color_id{9});
    REQUIRE(models.read(ent).get_state(1, 1, 1) == voxel_state{4});
    REQUIRE(models.read(ent).pivot() == vec3f{2.0F, 3.0F, 4.0F});
    REQUIRE(pending->view().get_color(1, 1, 1) == color_id{7});
    REQUIRE(snapshot.read().get_color(1, 1, 1) == color_id{7});
    auto replacement_builder = store.create_builder({2, 3, 4});
    REQUIRE(replacement_builder);
    const auto replacement = models.publish_static(std::move(*replacement_builder));
    REQUIRE(replacement);
    REQUIRE(models.assign_static(ent, *replacement));
    REQUIRE_FALSE(borrowed.valid());
    REQUIRE_FALSE(store.acquire_read(original));
    REQUIRE(models.read(ent).size() == vec3i{2, 3, 4});
    REQUIRE(pending->view().size() == vec3i{8, 8, 8});
    REQUIRE(snapshot.read().get_color(1, 1, 1) == color_id{7});
    pending->reset();
}

TEST_CASE(
    "runtime model replacement rejects active writers without consuming incoming ownership",
    "[world][model_gateway][model_runtime]"
) {
    world w;
    auto& models = w.system<model_system>();
    auto& store  = models.store();
    auto built   = store.create_builder({4, 4, 4});
    REQUIRE(built);
    auto first = store.create_dynamic(std::move(*built));
    REQUIRE(first);
    auto next_builder = store.create_builder({3, 3, 3});
    REQUIRE(next_builder);
    auto next = store.create_dynamic(std::move(*next_builder));
    REQUIRE(next);
    const auto ent = w.create().get_entity();
    const vw::content::asset_ref first_source{"models/first.voxm"};
    const vw::content::asset_ref next_source{"models/next.voxm"};
    auto pending = store.begin_edit(*first);
    REQUIRE(pending);
    const auto busy_incoming = models.adopt(ent, store, std::move(*first), first_source);
    REQUIRE_FALSE(busy_incoming);
    REQUIRE(busy_incoming.error() == vw::content::model_error::busy_writer);
    REQUIRE(first->valid());
    REQUIRE_FALSE(w.has<model_component>(ent));
    pending->abort();
    REQUIRE(models.adopt(ent, store, std::move(*first), first_source));
    const auto first_ref = models.reference(ent);
    REQUIRE(models.edit(ent, [&](auto&) {
        const auto refused = models.adopt(ent, store, std::move(*next), next_source);
        REQUIRE_FALSE(refused);
        REQUIRE(refused.error() == vw::content::model_error::busy_writer);
        REQUIRE(next->valid());
        REQUIRE(models.reference(ent) == first_ref);
        REQUIRE(w.get<model_component>(ent).source == first_source);
    }));
    REQUIRE(models.adopt(ent, store, std::move(*next), next_source));
    REQUIRE_FALSE(store.acquire_read(first_ref));
    REQUIRE(w.get<model_component>(ent).source == next_source);
    const auto final_ref = models.reference(ent);
    w.modify(ent).without<model_component>();
    REQUIRE_FALSE(store.acquire_read(final_ref));
}

TEST_CASE(
    "runtime model ownership is released by destruction and cannot cross recycled entities",
    "[world][model_gateway][model_runtime]"
) {
    world w;
    auto& models = w.system<model_system>();
    auto& store  = models.store();
    auto built   = store.create_builder({4, 4, 4});
    REQUIRE(built);
    auto dynamic = store.create_dynamic(std::move(*built));
    REQUIRE(dynamic);
    const auto ref   = dynamic->reference();
    const auto first = w.create().get_entity();
    REQUIRE(models.adopt(first, store, std::move(*dynamic)));
    auto pending = store.acquire_read(ref);
    REQUIRE(pending);
    w.destroy(first);
    REQUIRE_FALSE(store.acquire_read(ref));
    REQUIRE(pending->view().size() == vec3i{4, 4, 4});
    const auto next = w.create().get_entity();
    REQUIRE(next.index == first.index);
    REQUIRE(next != first);
    const auto invalid_bind = models.adopt(first, store, std::move(*dynamic));
    REQUIRE_FALSE(invalid_bind);
    REQUIRE_FALSE(w.has<model_component>(next));
    pending->reset();
}

TEST_CASE(
    "direct component replacement retires an owned model and rejects borrowed dynamic assignment",
    "[world][model_gateway][model_runtime]"
) {
    world w;
    auto& models        = w.system<model_system>();
    auto& store         = models.store();
    auto first_builder  = store.create_builder({4, 4, 4});
    auto second_builder = store.create_builder({3, 3, 3});
    REQUIRE(first_builder);
    REQUIRE(second_builder);
    auto first  = store.create_dynamic(std::move(*first_builder));
    auto second = store.create_dynamic(std::move(*second_builder));
    REQUIRE(first);
    REQUIRE(second);
    const auto first_ref  = first->reference();
    const auto second_ref = second->reference();
    const auto first_ent  = w.create().get_entity();
    const auto second_ent = w.create().get_entity();
    REQUIRE(models.adopt(first_ent, store, std::move(*first)));
    REQUIRE(models.adopt(second_ent, store, std::move(*second)));
    w.step();
    w.edit<model_component>(first_ent).resource = models.resource(second_ent);
    models.settle_edits();
    REQUIRE_FALSE(store.acquire_read(first_ref));
    REQUIRE(store.acquire_read(second_ref));
    REQUIRE_FALSE(models.resource(first_ent));
    REQUIRE(models.reference(second_ent) == second_ref);
    REQUIRE(models.edit(second_ent, [](auto& access) { access.set_voxel(0, 0, 0, color_id{7}); }));
}

TEST_CASE(
    "runtime dynamic bindings validate their store and preserve content after failed edits",
    "[world][model_gateway][model_runtime]"
) {
    world w;
    vw::content::model_store external{
        w.resource<vw::content::model_registry>().get_identity_pool()
    };
    auto& models = w.system<model_system>();
    auto built   = external.create_builder({4, 4, 4});
    REQUIRE(built);
    REQUIRE(built->fill(color_id{7}));
    auto dynamic = external.create_dynamic(std::move(*built));
    REQUIRE(dynamic);
    const auto ent         = w.create().get_entity();
    const auto wrong_store = models.adopt(ent, models.store(), std::move(*dynamic));
    REQUIRE_FALSE(wrong_store);
    REQUIRE(wrong_store.error() == vw::content::model_error::wrong_store);
    REQUIRE(dynamic->valid());
    REQUIRE(models.adopt(ent, external, std::move(*dynamic)));
    const auto ref      = models.reference(ent);
    const auto revision = models.read(ent).revision();
    const auto failed   = models.edit(ent, [](auto& access) {
        access.set_voxel(0, 0, 0, color_id{9});
        access.set_voxel(4, 0, 0, color_id{9});
    });
    REQUIRE_FALSE(failed);
    REQUIRE(failed.error() == vw::content::model_error::invalid_position);
    REQUIRE(models.read(ent).revision() == revision);
    REQUIRE(models.read(ent).get_color(0, 0, 0) == color_id{7});
    models.remove(ent);
    REQUIRE_FALSE(external.acquire_read(ref));
}

TEST_CASE(
    "removing a runtime owner during an edit cancels publication while pending readers survive",
    "[world][model_gateway][model_runtime]"
) {
    world w;
    auto& models = w.system<model_system>();
    auto& store  = models.store();
    auto built   = store.create_builder({4, 4, 4});
    REQUIRE(built);
    REQUIRE(built->fill(color_id{7}));
    auto created = store.create_dynamic(std::move(*built));
    REQUIRE(created);
    const auto ref = created->reference();
    const auto ent = w.create().get_entity();
    REQUIRE(models.adopt(ent, store, std::move(*created)));
    auto pending = store.acquire_read(ref);
    REQUIRE(pending);
    const auto edited = models.edit(ent, [&](auto& access) {
        access.set_voxel(0, 0, 0, color_id{9});
        models.remove(ent);
    });
    REQUIRE_FALSE(edited);
    REQUIRE(edited.error() == vw::content::model_error::canceled);
    REQUIRE_FALSE(store.acquire_read(ref));
    REQUIRE(pending->view().get_color(0, 0, 0) == color_id{7});
    pending->reset();
}

TEST_CASE(
    "runtime bindings reject stores with a different graphics identity namespace",
    "[world][model_gateway][model_runtime]"
) {
    vw::content::model_store foreign;
    world w;
    auto& models         = w.system<model_system>();
    auto foreign_scope   = foreign.create_scope();
    auto static_builder  = foreign.create_builder({4, 4, 4});
    auto dynamic_builder = foreign.create_builder({4, 4, 4});
    REQUIRE(foreign_scope);
    REQUIRE(static_builder);
    REQUIRE(dynamic_builder);
    const auto id = foreign.publish_static(std::move(*static_builder), *foreign_scope);
    REQUIRE(id);
    const auto resource = vw::content::resource_from(foreign, *id);
    REQUIRE(resource);
    auto dynamic = foreign.create_dynamic(std::move(*dynamic_builder));
    REQUIRE(dynamic);
    const auto ent            = w.create().get_entity();
    const auto refused_static = models.assign_static(ent, *resource);
    REQUIRE_FALSE(refused_static);
    REQUIRE(refused_static.error() == vw::content::model_error::wrong_store);
    const auto refused_dynamic = models.adopt(ent, foreign, std::move(*dynamic));
    REQUIRE_FALSE(refused_dynamic);
    REQUIRE(refused_dynamic.error() == vw::content::model_error::wrong_store);
    REQUIRE(dynamic->valid());
    REQUIRE_FALSE(w.has<model_component>(ent));
}

TEST_CASE(
    "document copies isolate shared sources and restore all channels monotonically",
    "[world][model_document]"
) {
    world w;
    auto& models = w.system<model_system>();
    auto source =
        vw::content::create_model_resource(w.resource<vw::content::model_registry>(), {4, 4, 4});
    {
        auto writer = source.edit();
        writer.set_voxel({0, 0, 0}, {color_id{3}, material_id{4}});
        writer.set_state({0, 0, 0}, voxel_state{5});
        writer.set_pivot({1.0F, 2.0F, 3.0F});
    }
    const vw::content::asset_ref path{"models/document.voxm"};
    const auto first  = w.create().get_entity();
    const auto second = w.create().get_entity();
    REQUIRE(models.assign_copy(first, source, path));
    REQUIRE(models.assign_copy(second, source, path));
    const auto original_ref = models.reference(first);
    REQUIRE(original_ref.kind == vw::content::model_kind::dynamic_instance);
    REQUIRE(models.reference(second) != original_ref);
    auto before = models.capture(first);
    REQUIRE(before);
    REQUIRE(models.edit(first, [](auto& edit) {
        edit.set_voxel({0, 0, 0}, {color_id{6}, material_id{7}});
        edit.set_state({0, 0, 0}, voxel_state{8});
        edit.set_pivot({3.0F, 2.0F, 1.0F});
    }));
    auto after = models.capture(first);
    REQUIRE(after);
    REQUIRE(models.restore(first, *before));
    REQUIRE(models.reference(first) == original_ref);
    REQUIRE(models.read(first).revision() == 3);
    REQUIRE(models.read(first).get_voxel({0, 0, 0}) == voxel{color_id{3}, material_id{4}});
    REQUIRE(models.read(first).get_state({0, 0, 0}) == voxel_state{5});
    REQUIRE(models.read(first).pivot() == vec3f{1.0F, 2.0F, 3.0F});
    REQUIRE(models.restore(first, *after));
    REQUIRE(models.read(first).revision() == 4);
    REQUIRE(models.read(first).get_state({0, 0, 0}) == voxel_state{8});
    REQUIRE(models.read(second).get_state({0, 0, 0}) == voxel_state{5});
    REQUIRE(source.read().get_voxel({0, 0, 0}) == voxel{color_id{3}, material_id{4}});
    REQUIRE(w.get<model_component>(first).source == path);
    REQUIRE(models.assign_copy(first, source, path));
    REQUIRE(models.reference(first) != original_ref);
    REQUIRE(before->view().revision() == 1);
    REQUIRE_FALSE(models.store().acquire_read(original_ref));
}

TEST_CASE(
    "document resize and deletion undo retain versions without resurrecting owners",
    "[world][model_document]"
) {
    world w;
    auto& models = w.system<model_system>();
    auto source =
        vw::content::create_model_resource(w.resource<vw::content::model_registry>(), {4, 4, 4});
    source.edit().fill(color_id{3});
    const auto ent = w.create().get_entity();
    const vw::content::asset_ref path{"models/original.voxm"};
    REQUIRE(models.assign_copy(ent, source, path));
    const auto original_ref = models.reference(ent);
    auto before             = models.capture(ent);
    REQUIRE(before);
    auto enlarged = vw::content::resized(
        source, {1, 0, 0}, {0, 0, 0}, w.resource<vw::content::model_registry>()
    );
    REQUIRE(enlarged);
    REQUIRE(models.replace_content(ent, enlarged.read()));
    const auto enlarged_ref = models.reference(ent);
    REQUIRE(enlarged_ref != original_ref);
    REQUIRE(models.read(ent).size() == vec3i{5, 4, 4});
    REQUIRE(models.restore(ent, *before));
    REQUIRE(models.read(ent).size() == vec3i{4, 4, 4});
    REQUIRE(models.reference(ent) != original_ref);
    REQUIRE(models.reference(ent) != enlarged_ref);
    w.destroy(ent);
    const auto replacement = w.create().get_entity();
    REQUIRE(replacement != ent);
    REQUIRE(models.restore(replacement, *before, path));
    REQUIRE(models.read(replacement).get_color({0, 0, 0}) == color_id{3});
    REQUIRE(w.get<model_component>(replacement).source == path);
    REQUIRE(models.reference(replacement) != original_ref);
    REQUIRE(before->view().size() == vec3i{4, 4, 4});
}

TEST_CASE(
    "document replacement refuses busy edits and imports foreign retained versions",
    "[world][model_document]"
) {
    vw::content::model_store foreign;
    auto content = foreign.create_builder({4, 4, 4}, 16);
    REQUIRE(content);
    REQUIRE(content->fill(color_id{7}));
    auto owner = foreign.create_dynamic(std::move(*content));
    REQUIRE(owner);
    auto version = foreign.acquire_read(owner->reference());
    REQUIRE(version);
    world w;
    auto& models   = w.system<model_system>();
    const auto ent = w.create().get_entity();
    REQUIRE(models.restore(ent, *version));
    REQUIRE(models.read(ent).world_units_per_voxel() == 16);
    REQUIRE(models.read(ent).revision() == 1);
    const auto ref = models.reference(ent);
    REQUIRE(models.edit(ent, [&](auto& access) {
        const auto refused = models.restore(ent, *version);
        REQUIRE_FALSE(refused);
        REQUIRE(refused.error() == vw::content::model_error::busy_writer);
        access.set_voxel(0, 0, 0, color_id{9});
    }));
    REQUIRE(models.reference(ent) == ref);
    REQUIRE(models.read(ent).revision() == 2);
    REQUIRE(models.read(ent).get_color(0, 0, 0) == color_id{9});
    REQUIRE(version->view().get_color(0, 0, 0) == color_id{7});
    vw::content::content_read_view invalid;
    REQUIRE_FALSE(models.replace_content(ent, invalid));
    REQUIRE(models.reference(ent) == ref);
    REQUIRE(models.read(ent).revision() == 2);
}
