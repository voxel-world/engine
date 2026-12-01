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
        auto built   = vw::content::model_draft::create({4, 4, 4});
        REQUIRE(built);
        REQUIRE(built->fill(color_id{7}));
        const entity ent = w.create().with<transform_component>().get_entity();
        if (editable) {
            auto owner = models.store().create_dynamic(std::move(*built));
            REQUIRE(owner);
            REQUIRE(models.adopt(ent, std::move(*owner)));
        } else {
            auto resource = models.publish_static(std::move(*built));
            REQUIRE(resource);
            REQUIRE(models.assign_static(ent, *resource));
        }
        w.edit<model_component>(ent).visible = false;
        w.step();
        REQUIRE_FALSE(w.get<model_bounds_component>(ent).valid);
        const auto identity = w.get<model_component>(ent).handle.id();
        w.update(0.0F);

        w.edit<model_component>(ent).visible = true;
        models.refresh_bounds();

        CHECK(w.get<model_component>(ent).handle.id() == identity);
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
    "model edits isolate bounds and channels of other instances", "[world][model_gateway]"
) {
    world w;
    auto& models = w.system<model_system>();
    auto draft   = vw::content::model_draft::create({8, 8, 8}).value();
    draft.fill(color_id{7}).value();
    const auto source = models.publish_static(std::move(draft)).value();
    const auto first  = w.create().with<transform_component>().get_entity();
    const auto second = w.create().with<transform_component>().get_entity();
    REQUIRE(models.assign_copy(first, source));
    REQUIRE(models.assign_static(second, source));
    w.step();
    const auto revision       = w.get<model_bounds_component>(second).revision;
    const auto first_revision = w.get<model_bounds_component>(first).revision;
    REQUIRE(models.edit(first, [](auto& edit) {
        edit.set_pivot({2.0F, 3.0F, 4.0F}).value();
        edit.set_voxel({1, 1, 1}, color_id{9}).value();
        edit.set_state({1, 1, 1}, voxel_state{5}).value();
    }));
    w.update(0.0F);
    models.refresh_bounds();
    REQUIRE(w.get<model_bounds_component>(second).revision == revision);
    REQUIRE(w.get<model_bounds_component>(first).revision > first_revision);
    REQUIRE(w.get<model_component>(first).handle.read()->pivot() == vec3f{2.0F, 3.0F, 4.0F});
    REQUIRE(w.get<model_component>(second).handle.read()->pivot() == vec3f{});
    REQUIRE(w.get<model_component>(second).handle.read()->voxel_at({1, 1, 1}).color == color_id{7});
    REQUIRE(w.get<model_component>(second).handle.read()->state_at({1, 1, 1}) == voxel_state{});
    auto held = models.capture(first).value();
    REQUIRE(models.replace_content(first, vw::content::model_draft::create({3, 4, 5}).value()));
    models.remove(second);
    models.refresh_bounds();
    REQUIRE_FALSE(w.has<model_component>(second));
    REQUIRE(w.get<model_component>(first).handle.read()->size() == vec3i{3, 4, 5});
    REQUIRE(held.read().size() == vec3i{8, 8, 8});
    REQUIRE(held.read().voxel_at({1, 1, 1}).color == color_id{9});
    REQUIRE(held.read().state_at({1, 1, 1}) == voxel_state{5});
}

TEST_CASE(
    "model gateways keep visual bindings through grid metadata transitions",
    "[world][model_gateway]"
) {
    world w;
    const auto visual =
        w.system<model_system>()
            .publish_static(vw::content::model_draft::create({4, 6, 8}).value())
            .value();
    const auto terrain =
        w.system<model_system>()
            .publish_static(vw::content::model_draft::create({64, 64, 64}).value())
            .value();
    auto volume    = std::make_shared<vw::content::chunk_volume>(terrain);
    const auto ent = w.create().with<transform_component>().get_entity();
    auto& models   = w.system<model_system>();
    REQUIRE(models.assign_static(ent, visual));
    w.step();
    w.modify(ent).with(world_grid_component{volume});
    models.refresh_bounds();
    REQUIRE(w.get<model_component>(ent).handle.id() == visual.id());
    REQUIRE(w.get<model_component>(ent).handle.read()->size() == vec3i{4, 6, 8});
    w.edit<world_grid_component>(ent).volume.reset();
    models.refresh_bounds();
    REQUIRE(w.get<model_component>(ent).handle.id() == visual.id());
    w.modify(ent).without<world_grid_component>();
    models.refresh_bounds();
    REQUIRE(w.get<model_component>(ent).handle.id() == visual.id());
    REQUIRE(w.get<model_bounds_component>(ent).valid);
}

TEST_CASE(
    "runtime model bindings share immutable static content", "[world][model_gateway][model_runtime]"
) {
    world w;
    auto& models = w.system<model_system>();
    auto built   = vw::content::model_draft::create({8, 8, 8});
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
    REQUIRE(
        w.get<model_component>(first).handle.id() == w.get<model_component>(second).handle.id()
    );
    REQUIRE(w.get<model_component>(second).handle.read()->voxel_at({1, 1, 1}).color == color_id{7});
    bool invoked      = false;
    const auto edited = models.edit(first, [&](auto&) { invoked = true; });
    REQUIRE_FALSE(edited);
    REQUIRE(edited.error() == vw::content::model_error::immutable_model);
    REQUIRE_FALSE(invoked);
    models.remove(first);
    REQUIRE(w.get<model_component>(second).handle.valid());
    REQUIRE(w.get<model_component>(second).source == source);
}

TEST_CASE(
    "runtime model ownership survives edits and releases on replacement with pending reads",
    "[world][model_gateway][model_runtime]"
) {
    world w;
    auto& models = w.system<model_system>();
    auto& store  = models.store();
    auto built   = vw::content::model_draft::create({8, 8, 8});
    REQUIRE(built);
    REQUIRE(built->fill(color_id{7}));
    auto created = store.create_dynamic(std::move(*built));
    REQUIRE(created);
    const auto original = created->handle();
    const auto ent      = w.create().with<transform_component>().get_entity();
    const auto other    = w.create().with<transform_component>().get_entity();
    REQUIRE(models.adopt(ent, std::move(*created)));
    REQUIRE_FALSE(created->handle().valid());
    REQUIRE(w.get<model_component>(ent).handle.id() == original.id());
    const auto borrowed       = w.get<model_component>(ent).handle;
    const auto copied_binding = models.assign_static(other, borrowed);
    REQUIRE_FALSE(copied_binding);
    REQUIRE_FALSE(w.has<model_component>(other));
    auto pending = original.snapshot();
    REQUIRE(pending);
    auto snapshot = borrowed.snapshot();
    REQUIRE(snapshot);
    const auto old_revision = w.get<model_component>(ent).handle.read()->revision();
    REQUIRE(models.edit(ent, [](auto& access) {
        access.set_voxel({1, 1, 1}, color_id{9}).value();
        access.set_state({1, 1, 1}, voxel_state{4}).value();
        access.set_pivot({2.0F, 3.0F, 4.0F}).value();
    }));
    w.update(0.0F);
    models.refresh_bounds();
    REQUIRE(w.get<model_component>(ent).handle.id() == original.id());
    REQUIRE(w.get<model_component>(ent).handle.read()->revision() > old_revision);
    REQUIRE(w.get<model_component>(ent).handle.read()->voxel_at({1, 1, 1}).color == color_id{9});
    REQUIRE(w.get<model_component>(ent).handle.read()->state_at({1, 1, 1}) == voxel_state{4});
    REQUIRE(w.get<model_component>(ent).handle.read()->pivot() == vec3f{2.0F, 3.0F, 4.0F});
    REQUIRE(pending->read().voxel_at({1, 1, 1}).color == color_id{7});
    REQUIRE(snapshot->read().voxel_at({1, 1, 1}).color == color_id{7});
    auto replacement_builder = vw::content::model_draft::create({2, 3, 4});
    REQUIRE(replacement_builder);
    const auto replacement = models.publish_static(std::move(*replacement_builder));
    REQUIRE(replacement);
    REQUIRE(models.assign_static(ent, *replacement));
    REQUIRE_FALSE(borrowed.valid());
    REQUIRE_FALSE(original.snapshot());
    REQUIRE(w.get<model_component>(ent).handle.read()->size() == vec3i{2, 3, 4});
    REQUIRE(pending->read().size() == vec3i{8, 8, 8});
    REQUIRE(snapshot->read().voxel_at({1, 1, 1}).color == color_id{7});
}

TEST_CASE(
    "runtime model replacement rejects active writers without consuming incoming ownership",
    "[world][model_gateway][model_runtime]"
) {
    world w;
    auto& models = w.system<model_system>();
    auto& store  = models.store();
    auto built   = vw::content::model_draft::create({4, 4, 4});
    REQUIRE(built);
    auto first = store.create_dynamic(std::move(*built));
    REQUIRE(first);
    auto next_builder = vw::content::model_draft::create({3, 3, 3});
    REQUIRE(next_builder);
    auto next = store.create_dynamic(std::move(*next_builder));
    REQUIRE(next);
    const auto ent = w.create().get_entity();
    const vw::content::asset_ref first_source{"models/first.voxm"};
    const vw::content::asset_ref next_source{"models/next.voxm"};
    auto pending = first->edit();
    REQUIRE(pending);
    const auto busy_incoming = models.adopt(ent, std::move(*first), first_source);
    REQUIRE_FALSE(busy_incoming);
    REQUIRE(busy_incoming.error() == vw::content::model_error::busy_writer);
    REQUIRE(first->handle().valid());
    REQUIRE_FALSE(w.has<model_component>(ent));
    *pending = {};
    REQUIRE(models.adopt(ent, std::move(*first), first_source));
    const auto first_ref = w.get<model_component>(ent).handle;
    REQUIRE(models.edit(ent, [&](auto&) {
        const auto refused = models.adopt(ent, std::move(*next), next_source);
        REQUIRE_FALSE(refused);
        REQUIRE(refused.error() == vw::content::model_error::busy_writer);
        REQUIRE(next->handle().valid());
        REQUIRE(w.get<model_component>(ent).handle.id() == first_ref.id());
        REQUIRE(w.get<model_component>(ent).source == first_source);
    }));
    REQUIRE(models.adopt(ent, std::move(*next), next_source));
    REQUIRE_FALSE(first_ref.snapshot());
    REQUIRE(w.get<model_component>(ent).source == next_source);
    const auto final_ref = w.get<model_component>(ent).handle;
    w.modify(ent).without<model_component>();
    REQUIRE_FALSE(final_ref.snapshot());
}

TEST_CASE(
    "runtime model ownership is released by destruction and cannot cross recycled entities",
    "[world][model_gateway][model_runtime]"
) {
    world w;
    auto& models = w.system<model_system>();
    auto& store  = models.store();
    auto built   = vw::content::model_draft::create({4, 4, 4});
    REQUIRE(built);
    auto dynamic = store.create_dynamic(std::move(*built));
    REQUIRE(dynamic);
    const auto ref   = dynamic->handle();
    const auto first = w.create().get_entity();
    REQUIRE(models.adopt(first, std::move(*dynamic)));
    auto pending = ref.snapshot();
    REQUIRE(pending);
    w.destroy(first);
    REQUIRE_FALSE(ref.snapshot());
    REQUIRE(pending->read().size() == vec3i{4, 4, 4});
    const auto next = w.create().get_entity();
    REQUIRE(next.index == first.index);
    REQUIRE(next != first);
    const auto invalid_bind = models.adopt(first, std::move(*dynamic));
    REQUIRE_FALSE(invalid_bind);
    REQUIRE_FALSE(w.has<model_component>(next));
}

TEST_CASE(
    "direct component replacement retires an owned model and rejects borrowed dynamic assignment",
    "[world][model_gateway][model_runtime]"
) {
    world w;
    auto& models        = w.system<model_system>();
    auto& store         = models.store();
    auto first_builder  = vw::content::model_draft::create({4, 4, 4});
    auto second_builder = vw::content::model_draft::create({3, 3, 3});
    REQUIRE(first_builder);
    REQUIRE(second_builder);
    auto first  = store.create_dynamic(std::move(*first_builder));
    auto second = store.create_dynamic(std::move(*second_builder));
    REQUIRE(first);
    REQUIRE(second);
    const auto first_ref  = first->handle();
    const auto second_ref = second->handle();
    const auto first_ent  = w.create().get_entity();
    const auto second_ent = w.create().get_entity();
    REQUIRE(models.adopt(first_ent, std::move(*first)));
    REQUIRE(models.adopt(second_ent, std::move(*second)));
    w.step();
    w.edit<model_component>(first_ent).handle = w.get<model_component>(second_ent).handle;
    models.settle_edits();
    REQUIRE_FALSE(first_ref.snapshot());
    REQUIRE(second_ref.snapshot());
    REQUIRE_FALSE(w.get<model_component>(first_ent).handle.valid());
    REQUIRE(w.get<model_component>(second_ent).handle.id() == second_ref.id());
    REQUIRE(models.edit(second_ent, [](auto& access) {
        access.set_voxel({0, 0, 0}, color_id{7}).value();
    }));
}

TEST_CASE(
    "runtime dynamic bindings reject foreign owners and preserve content after failed edits",
    "[world][model_gateway][model_runtime]"
) {
    world w;
    vw::content::model_store external;
    auto& models = w.system<model_system>();
    auto built   = vw::content::model_draft::create({4, 4, 4});
    REQUIRE(built);
    REQUIRE(built->fill(color_id{7}));
    auto dynamic = external.create_dynamic(std::move(*built));
    REQUIRE(dynamic);
    const auto ent         = w.create().get_entity();
    const auto wrong_store = models.adopt(ent, std::move(*dynamic));
    REQUIRE_FALSE(wrong_store);
    REQUIRE(wrong_store.error() == vw::content::model_error::wrong_store);
    REQUIRE(dynamic->handle().valid());
    auto local =
        models.store().create_dynamic(vw::content::copy_draft(*dynamic->handle().read()).value());
    REQUIRE(local);
    REQUIRE(models.adopt(ent, std::move(*local)));
    const auto ref      = w.get<model_component>(ent).handle;
    const auto revision = w.get<model_component>(ent).handle.read()->revision();
    const auto failed   = models.edit(ent, [](auto& access) {
        access.set_voxel({0, 0, 0}, color_id{9}).value();
        return access.set_voxel({4, 0, 0}, color_id{9});
    });
    REQUIRE_FALSE(failed);
    REQUIRE(failed.error() == vw::content::model_error::invalid_position);
    REQUIRE(w.get<model_component>(ent).handle.read()->revision() == revision);
    REQUIRE(w.get<model_component>(ent).handle.read()->voxel_at({0, 0, 0}).color == color_id{7});
    models.remove(ent);
    REQUIRE_FALSE(ref.snapshot());
}

TEST_CASE(
    "removing a runtime owner during an edit cancels publication while pending readers survive",
    "[world][model_gateway][model_runtime]"
) {
    world w;
    auto& models = w.system<model_system>();
    auto& store  = models.store();
    auto built   = vw::content::model_draft::create({4, 4, 4});
    REQUIRE(built);
    REQUIRE(built->fill(color_id{7}));
    auto created = store.create_dynamic(std::move(*built));
    REQUIRE(created);
    const auto ref = created->handle();
    const auto ent = w.create().get_entity();
    REQUIRE(models.adopt(ent, std::move(*created)));
    auto pending = ref.snapshot();
    REQUIRE(pending);
    const auto edited = models.edit(ent, [&](auto& access) {
        access.set_voxel({0, 0, 0}, color_id{9}).value();
        models.remove(ent);
    });
    REQUIRE_FALSE(edited);
    REQUIRE(edited.error() == vw::content::model_error::canceled);
    REQUIRE_FALSE(ref.snapshot());
    REQUIRE(pending->read().voxel_at({0, 0, 0}).color == color_id{7});
}

TEST_CASE(
    "runtime bindings reject models owned by a different store",
    "[world][model_gateway][model_runtime]"
) {
    vw::content::model_store foreign;
    world w;
    auto& models         = w.system<model_system>();
    auto foreign_scope   = foreign.create_scope();
    auto static_builder  = vw::content::model_draft::create({4, 4, 4});
    auto dynamic_builder = vw::content::model_draft::create({4, 4, 4});
    REQUIRE(foreign_scope);
    REQUIRE(static_builder);
    REQUIRE(dynamic_builder);
    const auto id = foreign.publish_static(*foreign_scope, std::move(*static_builder));
    REQUIRE(id);
    auto dynamic = foreign.create_dynamic(std::move(*dynamic_builder));
    REQUIRE(dynamic);
    const auto ent            = w.create().get_entity();
    const auto refused_static = models.assign_static(ent, *id);
    REQUIRE_FALSE(refused_static);
    REQUIRE(refused_static.error() == vw::content::model_error::wrong_store);
    const auto refused_dynamic = models.adopt(ent, std::move(*dynamic));
    REQUIRE_FALSE(refused_dynamic);
    REQUIRE(refused_dynamic.error() == vw::content::model_error::wrong_store);
    REQUIRE(dynamic->handle().valid());
    REQUIRE_FALSE(w.has<model_component>(ent));
}

TEST_CASE(
    "document copies isolate shared sources and restore all channels monotonically",
    "[world][model_document]"
) {
    world w;
    auto& models = w.system<model_system>();
    auto draft   = vw::content::model_draft::create({4, 4, 4}).value();
    draft.set_voxel({0, 0, 0}, {color_id{3}, material_id{4}}).value();
    draft.set_state({0, 0, 0}, voxel_state{5}).value();
    draft.set_pivot({1.0F, 2.0F, 3.0F}).value();

    auto source = models.publish_static(std::move(draft)).value();
    const vw::content::asset_ref path{"models/document.voxm"};
    const auto first  = w.create().get_entity();
    const auto second = w.create().get_entity();
    REQUIRE(models.assign_copy(first, source, path));
    REQUIRE(models.assign_copy(second, source, path));
    const auto original_ref = w.get<model_component>(first).handle;
    REQUIRE(w.get<model_component>(second).handle.id() != original_ref.id());
    auto before = models.capture(first);
    REQUIRE(before);
    REQUIRE(models.edit(first, [](auto& edit) {
        edit.set_voxel({0, 0, 0}, {color_id{6}, material_id{7}}).value();
        edit.set_state({0, 0, 0}, voxel_state{8}).value();
        edit.set_pivot({3.0F, 2.0F, 1.0F}).value();
    }));
    auto after = models.capture(first);
    REQUIRE(after);
    REQUIRE(models.restore(first, *before));
    REQUIRE(w.get<model_component>(first).handle.id() == original_ref.id());
    REQUIRE(w.get<model_component>(first).handle.read()->revision() == 3);
    REQUIRE(
        w.get<model_component>(first).handle.read()->voxel_at({0, 0, 0}) ==
        voxel{color_id{3}, material_id{4}}
    );
    REQUIRE(w.get<model_component>(first).handle.read()->state_at({0, 0, 0}) == voxel_state{5});
    REQUIRE(w.get<model_component>(first).handle.read()->pivot() == vec3f{1.0F, 2.0F, 3.0F});
    REQUIRE(models.restore(first, *after));
    REQUIRE(w.get<model_component>(first).handle.read()->revision() == 4);
    REQUIRE(w.get<model_component>(first).handle.read()->state_at({0, 0, 0}) == voxel_state{8});
    REQUIRE(w.get<model_component>(second).handle.read()->state_at({0, 0, 0}) == voxel_state{5});
    REQUIRE(source.read()->voxel_at({0, 0, 0}) == voxel{color_id{3}, material_id{4}});
    REQUIRE(w.get<model_component>(first).source == path);
    REQUIRE(models.assign_copy(first, source, path));
    REQUIRE(w.get<model_component>(first).handle.id() != original_ref.id());
    REQUIRE(before->read().revision() == 1);
    REQUIRE_FALSE(original_ref.snapshot());
}

TEST_CASE(
    "document resize and deletion undo retain versions without resurrecting owners",
    "[world][model_document]"
) {
    world w;
    auto& models = w.system<model_system>();
    auto draft   = vw::content::model_draft::create({4, 4, 4}).value();
    draft.fill(color_id{3}).value();
    auto source    = models.publish_static(std::move(draft)).value();
    const auto ent = w.create().get_entity();
    const vw::content::asset_ref path{"models/original.voxm"};
    REQUIRE(models.assign_copy(ent, source, path));
    const auto original_ref = w.get<model_component>(ent).handle;
    auto before             = models.capture(ent);
    REQUIRE(before);
    auto enlarged = vw::content::resized(*source.read(), {1, 0, 0}, {0, 0, 0});
    REQUIRE(enlarged);
    REQUIRE(models.replace_content(ent, std::move(*enlarged)));
    REQUIRE(w.get<model_component>(ent).handle.id() == original_ref.id());
    REQUIRE(w.get<model_component>(ent).handle.read()->size() == vec3i{5, 4, 4});
    REQUIRE(models.restore(ent, *before));
    REQUIRE(w.get<model_component>(ent).handle.read()->size() == vec3i{4, 4, 4});
    REQUIRE(w.get<model_component>(ent).handle.id() == original_ref.id());
    w.destroy(ent);
    const auto replacement = w.create().get_entity();
    REQUIRE(replacement != ent);
    REQUIRE(models.restore(replacement, *before, path));
    REQUIRE(
        w.get<model_component>(replacement).handle.read()->voxel_at({0, 0, 0}).color == color_id{3}
    );
    REQUIRE(w.get<model_component>(replacement).source == path);
    REQUIRE(w.get<model_component>(replacement).handle.id() != original_ref.id());
    REQUIRE(before->read().size() == vec3i{4, 4, 4});
}

TEST_CASE(
    "document replacement refuses busy edits and imports foreign retained versions",
    "[world][model_document]"
) {
    vw::content::model_store foreign;
    auto content = vw::content::model_draft::create({4, 4, 4}, 16);
    REQUIRE(content);
    REQUIRE(content->fill(color_id{7}));
    auto owner = foreign.create_dynamic(std::move(*content));
    REQUIRE(owner);
    auto version = owner->handle().snapshot();
    REQUIRE(version);
    world w;
    auto& models   = w.system<model_system>();
    const auto ent = w.create().get_entity();
    REQUIRE(models.restore(ent, *version));
    REQUIRE(w.get<model_component>(ent).handle.read()->world_units_per_voxel() == 16);
    REQUIRE(w.get<model_component>(ent).handle.read()->revision() == 1);
    const auto ref = w.get<model_component>(ent).handle;
    REQUIRE(models.edit(ent, [&](auto& access) {
        const auto refused = models.restore(ent, *version);
        REQUIRE_FALSE(refused);
        REQUIRE(refused.error() == vw::content::model_error::busy_writer);
        access.set_voxel({0, 0, 0}, color_id{9}).value();
    }));
    REQUIRE(w.get<model_component>(ent).handle.id() == ref.id());
    REQUIRE(w.get<model_component>(ent).handle.read()->revision() == 2);
    REQUIRE(w.get<model_component>(ent).handle.read()->voxel_at({0, 0, 0}).color == color_id{9});
    REQUIRE(version->read().voxel_at({0, 0, 0}).color == color_id{7});
    vw::content::model_snapshot invalid;
    REQUIRE_FALSE(models.restore(ent, invalid));
    REQUIRE(w.get<model_component>(ent).handle.id() == ref.id());
    REQUIRE(w.get<model_component>(ent).handle.read()->revision() == 2);
}
