#include <catch2/catch_test_macros.hpp>

import std;
import vw.core;
import vw.world.content;

using namespace vw;

static_assert(std::is_trivially_copyable_v<vw::content::model>);
static_assert(!std::is_copy_constructible_v<vw::content::model_snapshot>);
static_assert(!std::is_copy_constructible_v<vw::content::model_edit>);

TEST_CASE(
    "model draft validates extents, units and writes", "[model][draft]"
) {
    using vw::content::model_draft;
    using vw::content::model_error;
    REQUIRE(model_draft::create({0, 1, 1}).error() == model_error::invalid_extents);
    REQUIRE(model_draft::create({1, 65, 1}).error() == model_error::invalid_extents);
    REQUIRE(model_draft::create({1, 1, 1}, 0).error() == model_error::invalid_units);
    auto result = model_draft::create({64, 1, 9}, 2);
    REQUIRE(result);
    auto draft = std::move(*result);
    REQUIRE_FALSE(result->valid());
    REQUIRE(draft.set_voxel({64, 0, 0}, {}).error() == model_error::invalid_position);
    REQUIRE(draft.set_state({0, -1, 0}, {}).error() == model_error::invalid_position);
    REQUIRE(draft.fill_page({0, 0, 2}, {}).error() == model_error::invalid_position);
    REQUIRE(
        draft.set_pivot({std::numeric_limits<float32>::infinity(), 0, 0}).error() ==
        model_error::invalid_pivot
    );
    REQUIRE(draft.read().size() == vec3i{64, 1, 9});
    REQUIRE(draft.read().world_units_per_voxel() == 2);
    REQUIRE(draft.read().page_at({7, 0, 1}).extent == vec3i{8, 1, 1});
}

TEST_CASE(
    "model draft keeps independent channels across page publication", "[model][draft]"
) {
    vw::content::model_store store;
    auto draft = vw::content::model_draft::create({9, 2, 2}, 3);
    REQUIRE(draft);
    const voxel base{color_id{3}, material_id{1}};
    const voxel changed{color_id{3}, material_id{2}};
    const vec3i pos{8, 1, 1};
    REQUIRE(draft->fill(base));
    REQUIRE(draft->set_voxel(pos, changed));
    REQUIRE(draft->set_state(pos, voxel_state{5}));
    REQUIRE(draft->set_pivot({1, 2, 3}));
    const auto page = draft->read().page_at({1, 0, 0});
    REQUIRE(page.colors.is_uniform());
    REQUIRE_FALSE(page.materials.is_uniform());
    REQUIRE_FALSE(page.states.is_uniform());
    REQUIRE(draft->read().state_at(pos) == voxel_state{5});
    REQUIRE(draft->set_voxel(pos, changed));
    REQUIRE(draft->read().state_at(pos) == voxel_state{5});
    REQUIRE(draft->set_voxel({0, 0, 0}, {}));
    REQUIRE(draft->set_state({0, 0, 0}, voxel_state{6}));
    REQUIRE(draft->read().state_at({0, 0, 0}) == voxel_state{});
    const auto owner = store.create_dynamic(std::move(*draft)).value();
    const auto view  = *owner.handle().read();
    REQUIRE_FALSE(draft->valid());
    REQUIRE(view.pivot() == vec3f{1, 2, 3});
    REQUIRE(view.voxel_at(pos) == changed);
    REQUIRE(view.state_at(pos) == voxel_state{5});
    REQUIRE(view.voxel_at({0, 0, 0}) == voxel{});
}

TEST_CASE(
    "terrain drafts import uniform and partial dense pages with their materials",
    "[asset][model_access][terrain]"
) {
    vw::content::model_store store;
    auto draft = vw::content::model_draft::create({9, 9, 9}, 4);
    REQUIRE(draft);
    const voxel uniform{color_id{7}, material_id{2}};
    const voxel mixed{color_id{8}, material_id{3}};
    REQUIRE(draft->fill_page({0, 0, 0}, uniform));
    REQUIRE(draft->set_voxel({8, 8, 8}, mixed));
    REQUIRE(draft->set_voxel({8, 0, 1}, mixed));
    REQUIRE(draft->set_voxel({8, 0, 1}, voxel{color_id{}, material_id{3}}));
    const auto owner = store.create_dynamic(std::move(*draft)).value();
    const auto view  = *owner.handle().read();
    REQUIRE(view.size() == vec3i{9, 9, 9});
    REQUIRE(view.world_units_per_voxel() == 4);
    REQUIRE(view.voxel_at({7, 7, 7}) == uniform);
    REQUIRE(view.voxel_at({8, 8, 8}) == mixed);
    REQUIRE(view.voxel_at({8, 0, 1}) == voxel{});
    REQUIRE(view.voxel_at({8, 8, 7}) == voxel{});
}

TEST_CASE(
    "managed snapshots share dense pages and keep the previous revision after edits",
    "[asset][model_access]"
) {
    vw::content::model_store store;
    auto builder = vw::content::model_draft::create({64, 64, 64});
    REQUIRE(builder);
    REQUIRE(builder->set_voxel({1, 2, 3}, voxel{color_ids::gray[8], material_id{3}}));
    REQUIRE(builder->set_state({1, 2, 3}, voxel_state{7}));
    auto owner = store.create_dynamic(std::move(*builder));
    REQUIRE(owner);
    const auto resource    = owner->handle();
    const auto source_page = resource.read()->page_at({0, 0, 0}).colors;
    REQUIRE_FALSE(source_page.is_uniform());
    const auto before      = ::vw::content::model_diagnostics::inspect(store);
    auto first             = owner->handle().snapshot().value();
    auto second            = owner->handle().snapshot().value();
    const auto first_page  = first.read().page_at({0, 0, 0}).colors;
    const auto second_page = second.read().page_at({0, 0, 0}).colors;
    REQUIRE(first_page.dense.data() == source_page.dense.data());
    REQUIRE(second_page.dense.data() == source_page.dense.data());
    REQUIRE(
        first.read().page_at({0, 0, 0}).materials.dense.data() ==
        resource.read()->page_at({0, 0, 0}).materials.dense.data()
    );
    REQUIRE(
        first.read().page_at({0, 0, 0}).states.dense.data() ==
        resource.read()->page_at({0, 0, 0}).states.dense.data()
    );
    REQUIRE(
        ::vw::content::model_diagnostics::inspect(store).color_pool_allocated_bytes ==
        before.color_pool_allocated_bytes
    );
    REQUIRE(
        ::vw::content::model_diagnostics::inspect(store).active_leases == before.active_leases + 2
    );
    auto edit = owner->edit();
    REQUIRE(edit);
    REQUIRE(edit->set_voxel({1, 2, 3}, color_ids::air));
    REQUIRE(edit->commit());
    REQUIRE(resource.read()->voxel_at({1, 2, 3}).color.is_empty());
    REQUIRE(first.read().voxel_at({1, 2, 3}) == voxel{color_ids::gray[8], material_id{3}});
    REQUIRE(second.read().state_at({1, 2, 3}) == voxel_state{7});
}

TEST_CASE(
    "a controller snapshot outlives the managed store and lends its view to a worker",
    "[asset][model_access]"
) {
    vw::content::model_snapshot snapshot;
    {
        vw::content::model_store store;
        auto builder = vw::content::model_draft::create({64, 64, 64});
        REQUIRE(builder);
        REQUIRE(builder->set_voxel({1, 2, 3}, voxel{color_ids::gray[8], material_id{3}}));
        REQUIRE(builder->set_state({1, 2, 3}, voxel_state{7}));
        auto owner = store.create_dynamic(std::move(*builder));
        REQUIRE(owner);
        snapshot = owner->handle().snapshot().value();
        owner->reset();
    }
    bool read = false;
    std::thread worker{[view = snapshot.read(), &read] {
        read = view.voxel_at({1, 2, 3}) == voxel{color_ids::gray[8], material_id{3}} &&
            view.state_at({1, 2, 3}) == voxel_state{7};
    }};
    worker.join();
    REQUIRE(read);
}

TEST_CASE(
    "retained terrain queries all six boundary faces after its owner is removed",
    "[asset][model_access]"
) {
    vw::content::model_store store;
    auto builder = vw::content::model_draft::create({64, 64, 64});
    REQUIRE(builder);
    REQUIRE(builder->fill(color_ids::gray[8]));
    auto owner = store.create_dynamic(std::move(*builder));
    REQUIRE(owner);
    const auto resource = owner->handle();
    vw::content::chunk_volume staged{resource};
    for (const spatial::cube::face face : spatial::cube::faces) {
        staged.set_boundary_slice(face, staged.read_voxels());
    }
    REQUIRE(staged.boundaries_are_solid());
    auto lease = owner->handle().snapshot();
    REQUIRE(lease);
    REQUIRE(staged.retain_voxels(std::move(*lease)));
    owner->reset();
    REQUIRE_FALSE(staged.voxel_resource().valid());
    REQUIRE(staged.boundaries_are_solid());
    staged.set_boundary_air(spatial::cube::face::pos_x);
    REQUIRE_FALSE(staged.boundaries_are_solid());
    staged.set_boundary_slice(spatial::cube::face::pos_x, staged.read_voxels());
    REQUIRE(staged.boundaries_are_solid());
}

TEST_CASE(
    "retained terrain staging survives its owner and independently retains copies",
    "[asset][model_access]"
) {
    vw::content::model_store store;
    auto builder = vw::content::model_draft::create({64, 64, 64});
    REQUIRE(builder);
    REQUIRE(builder->set_voxel({1, 2, 3}, color_ids::gray[8]));
    auto owner = store.create_dynamic(std::move(*builder));
    REQUIRE(owner);
    const auto resource = owner->handle();
    vw::content::chunk_volume borrowed{resource};
    vw::content::chunk_volume staged{borrowed};
    auto lease = owner->handle().snapshot();
    REQUIRE(lease);
    REQUIRE(staged.retain_voxels(std::move(*lease)));
    owner->reset();
    REQUIRE_FALSE(borrowed.read_voxels().valid());
    REQUIRE_FALSE(staged.voxel_resource().valid());
    REQUIRE(staged.read_voxels().voxel_at({1, 2, 3}).color == color_ids::gray[8]);
    REQUIRE(::vw::content::model_diagnostics::inspect(store).active_leases == 1);
    {
        auto terrain = staged.clone_terrain();
        REQUIRE(::vw::content::model_diagnostics::inspect(store).active_leases == 2);
        REQUIRE(terrain.cover_payload().empty());
        REQUIRE(terrain.read_voxels().voxel_at({1, 2, 3}).color == color_ids::gray[8]);
    }
    REQUIRE(::vw::content::model_diagnostics::inspect(store).active_leases == 1);
    {
        vw::content::chunk_volume copied{staged};
        REQUIRE(::vw::content::model_diagnostics::inspect(store).active_leases == 2);
        auto imported = vw::content::copy_draft(copied.read_voxels());
        REQUIRE(imported);
        auto restored_owner = store.create_dynamic(std::move(*imported));
        REQUIRE(restored_owner);
        const auto restored_resource = restored_owner->handle();
        REQUIRE(copied.bind_voxels(restored_resource));
        REQUIRE(::vw::content::model_diagnostics::inspect(store).active_leases == 1);
        REQUIRE(copied.read_voxels().voxel_at({1, 2, 3}).color == color_ids::gray[8]);
    }
    auto wrong_builder = vw::content::model_draft::create({1, 1, 1});
    REQUIRE(wrong_builder);
    auto wrong_owner = store.create_dynamic(std::move(*wrong_builder));
    REQUIRE(wrong_owner);
    auto wrong_lease = wrong_owner->handle().snapshot();
    REQUIRE(wrong_lease);
    const auto rejected = staged.retain_voxels(std::move(*wrong_lease));
    REQUIRE_FALSE(rejected);
    REQUIRE(rejected.error() == vw::content::model_error::invalid_extents);
    REQUIRE(wrong_lease->valid());
    REQUIRE(staged.read_voxels().voxel_at({1, 2, 3}).color == color_ids::gray[8]);
}

TEST_CASE(
    "terrain bridges borrow managed storage without exposing a mutable model",
    "[asset][model_access]"
) {
    vw::content::model_store store;
    auto draft = vw::content::model_draft::create({64, 64, 64}).value();
    REQUIRE(draft.set_voxel({1, 2, 3}, color_ids::gray[8]));
    const auto first    = store.create_dynamic(std::move(draft)).value();
    const auto resource = first.handle();
    vw::content::chunk_volume source{resource};
    source.set_boundary_air(spatial::cube::face::neg_x);
    vw::content::cover_layer payload;
    REQUIRE(payload.set({1, 2, 3}, 2));
    source.set_cover_payload(std::move(payload));
    vw::content::chunk_volume bridge{source};
    auto builder = vw::content::copy_draft(*resource.read());
    REQUIRE(builder);
    auto owner = store.create_dynamic(std::move(*builder));
    REQUIRE(owner);
    const auto borrowed = owner->handle();
    REQUIRE(bridge.bind_voxels(borrowed));
    REQUIRE(bridge.voxel_resource().id() == borrowed.id());
    REQUIRE(bridge.read_voxels().voxel_at({1, 2, 3}).color == color_ids::gray[8]);
    REQUIRE(bridge.cover_payload().form_at({1, 2, 3}) == 2);
    REQUIRE(bridge.has_boundary_slice(spatial::cube::face::neg_x));
    REQUIRE(bridge.share_boundary() != source.share_boundary());
    REQUIRE_FALSE(bridge.bind_voxels({}));
    REQUIRE(bridge.voxel_resource().id() == borrowed.id());
    owner->reset();
    REQUIRE_FALSE(bridge.voxel_resource().valid());
}

TEST_CASE(
    "resource library gateways preserve source caching and saved voxel content",
    "[asset][model_access]"
) {
    struct directory_guard {
        std::filesystem::path path;
        ~directory_guard() {
            std::error_code error;
            std::filesystem::remove_all(path, error);
        }
    };
    const directory_guard root{
        std::filesystem::temp_directory_path() /
        std::format(
            "vw_resource_library_{}", std::chrono::steady_clock::now().time_since_epoch().count()
        )
    };
    vw::content::model_store store;
    const voxel_catalog catalog;
    vw::content::model_library library{store, catalog, root.path};
    auto draft = vw::content::model_draft::create({4, 5, 6}).value();
    REQUIRE(draft.set_voxel({1, 2, 3}, color_ids::green[4]));
    REQUIRE(draft.set_pivot({1, 2, 3}));
    const vw::content::asset_ref ref{"models/resource.voxm"};
    const auto published = library.adopt(ref, std::move(draft)).value();
    REQUIRE(library.load(ref)->id() == published.id());
    REQUIRE(library.save(ref, *published.read()));
    library.forget(ref);
    REQUIRE_FALSE(library.find(ref).valid());
    REQUIRE(published.valid());
    auto reloaded = library.load(ref).value();
    REQUIRE(reloaded.id() != published.id());
    REQUIRE(reloaded.read()->pivot() == vec3f{1, 2, 3});
    REQUIRE(reloaded.read()->voxel_at({1, 2, 3}).color == color_ids::green[4]);
    auto copy = library.load_content(ref).value();
    REQUIRE(copy.fill({}));
    REQUIRE(reloaded.read()->voxel_at({1, 2, 3}).color == color_ids::green[4]);
    library.clear_resources();
    REQUIRE_FALSE(published.valid());
    REQUIRE_FALSE(reloaded.valid());
}

TEST_CASE(
    "a borrowed model expires while its snapshot preserves all channels", "[model][snapshot]"
) {
    vw::content::model handle;
    vw::content::model_snapshot snapshot;
    {
        vw::content::model_store store;
        auto draft = vw::content::model_draft::create({9, 2, 1}, 3).value();
        REQUIRE(draft.set_voxel({8, 1, 0}, {color_id{9}, material_id{3}}));
        REQUIRE(draft.set_state({8, 1, 0}, voxel_state{7}));
        REQUIRE(draft.set_pivot({2, 1, 0}));
        auto owner       = store.create_dynamic(std::move(draft)).value();
        handle           = owner.handle();
        const auto alias = handle;
        snapshot         = handle.snapshot().value();
        auto edit        = owner.edit().value();
        REQUIRE(edit.fill({}));
        REQUIRE(edit.commit());
        REQUIRE(alias.id() == handle.id());
        REQUIRE(alias.read()->voxel_at({8, 1, 0}).is_empty());
    }
    REQUIRE_FALSE(handle.valid());
    REQUIRE_FALSE(handle.read());
    REQUIRE(snapshot.read().voxel_at({8, 1, 0}) == voxel{color_id{9}, material_id{3}});
    REQUIRE(snapshot.read().state_at({8, 1, 0}) == voxel_state{7});
    REQUIRE(snapshot.read().world_units_per_voxel() == 3);
    REQUIRE(snapshot.read().pivot() == vec3f{2, 1, 0});
}

TEST_CASE(
    "managed edits abort all writes after an invalid operation", "[asset][model_access]"
) {
    vw::content::model_store store;
    auto builder = vw::content::model_draft::create({2, 1, 1});
    REQUIRE(builder);
    auto owner = store.create_dynamic(std::move(*builder));
    REQUIRE(owner);
    const auto resource = owner->handle();
    const auto identity = resource.read()->revision();
    {
        auto uncommitted = owner->edit();
        REQUIRE(uncommitted);
        REQUIRE(uncommitted->set_voxel({0, 0, 0}, color_id{7}));
    }
    REQUIRE(resource.read()->voxel_at({0, 0, 0}).is_empty());
    REQUIRE(resource.read()->revision() == identity);
    auto edit = owner->edit();
    REQUIRE(edit);
    REQUIRE(edit->set_voxel({0, 0, 0}, color_id{9}));
    REQUIRE(
        edit->set_voxel({9, 0, 0}, color_id{7}).error() ==
        vw::content::model_error::invalid_position
    );
    REQUIRE(edit->commit().error() == vw::content::model_error::canceled);
    edit->abort();
    REQUIRE(resource.read()->voxel_at({0, 0, 0}).is_empty());
    REQUIRE(resource.read()->revision() == identity);
    REQUIRE(owner->edit());
}

TEST_CASE(
    "managed keys distinguish stores and recycled slots", "[asset][model_access]"
) {
    vw::content::model_store first;
    vw::content::model_store second;
    auto a = vw::content::model_draft::create({1, 1, 1});
    auto b = vw::content::model_draft::create({1, 1, 1});
    REQUIRE(a);
    REQUIRE(b);
    auto owner_a = first.create_dynamic(std::move(*a));
    auto owner_b = second.create_dynamic(std::move(*b));
    REQUIRE(owner_a);
    REQUIRE(owner_b);
    auto ra = owner_a->handle();
    auto rb = owner_b->handle();
    REQUIRE(ra.valid());
    REQUIRE(rb.valid());
    REQUIRE(ra.id() != rb.id());
    const auto old_key = ra.id();
    owner_a->reset();
    auto c = vw::content::model_draft::create({1, 1, 1});
    REQUIRE(c);
    auto owner_c = first.create_dynamic(std::move(*c));
    REQUIRE(owner_c);
    const auto rc = owner_c->handle();
    REQUIRE(rc.id() != old_key);
    REQUIRE_FALSE(ra.valid());
}

TEST_CASE(
    "borrowed publication metadata survives slot growth and rejects removed generations",
    "[asset][model_access]"
) {
    vw::content::model_store store;
    auto builder = vw::content::model_draft::create({1, 1, 1});
    REQUIRE(builder);
    REQUIRE(builder->set_voxel({0, 0, 0}, color_id{7}));
    auto owner = store.create_dynamic(std::move(*builder));
    REQUIRE(owner);
    const auto resource = owner->handle();
    const auto alias    = resource;
    const auto identity = alias.id();
    auto snapshot       = alias.snapshot().value();
    auto edit           = owner->edit().value();
    REQUIRE(edit.set_voxel({0, 0, 0}, color_id{9}));
    REQUIRE(edit.commit());
    std::vector<vw::content::model_owner> owners;
    for (uint32 i = 0; i < 256; ++i) {
        owners.push_back(
            store.create_dynamic(vw::content::model_draft::create({1, 1, 1}).value()).value()
        );
    }
    REQUIRE(alias.read()->voxel_at({0, 0, 0}).color == color_id{9});
    REQUIRE(alias.read()->revision() == 2);
    REQUIRE(snapshot.read().voxel_at({0, 0, 0}).color == color_id{7});
    REQUIRE(alias.id() == identity);
    owner->reset();
    auto replacement =
        store.create_dynamic(vw::content::model_draft::create({1, 1, 1}).value()).value();
    REQUIRE(replacement.handle().id() != identity);
    REQUIRE_FALSE(alias.valid());
    REQUIRE_FALSE(alias.read());
}

TEST_CASE(
    "borrowed static publication metadata expires when its scope resets", "[asset][model_access]"
) {
    vw::content::model_store store;
    auto scope = store.create_scope();
    REQUIRE(scope);
    auto builder = vw::content::model_draft::create({1, 1, 1});
    REQUIRE(builder);
    REQUIRE(builder->fill(color_id{7}));
    const auto handle = store.publish_static(*scope, std::move(*builder)).value();
    REQUIRE(handle.read()->voxel_at({0, 0, 0}).color == color_id{7});
    scope->reset();
    REQUIRE_FALSE(handle.valid());
    REQUIRE_FALSE(handle.read());
}

TEST_CASE(
    "managed occupied bounds read retained pages without publishing or copying content",
    "[asset][model_access][model_document]"
) {
    vw::content::model_store store;
    auto builder = vw::content::model_draft::create({17, 10, 9});
    REQUIRE(builder);
    REQUIRE(builder->set_voxel({1, 2, 3}, color_id{7}));
    REQUIRE(builder->set_voxel({7, 2, 3}, color_id{7}));
    REQUIRE(builder->set_voxel({16, 9, 8}, color_id{9}));
    auto owner = store.create_dynamic(std::move(*builder));
    REQUIRE(owner);
    const auto resource = owner->handle();
    auto original       = owner->handle().snapshot();
    REQUIRE(original);
    const auto before = ::vw::content::model_diagnostics::inspect(store);
    for (uint32 repeat = 0; repeat < 16; ++repeat) {
        const auto bounds = vw::content::occupied_bounds(*resource.read());
        REQUIRE(bounds);
        REQUIRE(bounds->min == vec3i{1, 2, 3});
        REQUIRE(bounds->max == vec3i{16, 9, 8});
        const auto from_view = vw::content::occupied_bounds(original->read());
        REQUIRE(from_view);
        REQUIRE(from_view->min == bounds->min);
        REQUIRE(from_view->max == bounds->max);
    }
    const auto after = ::vw::content::model_diagnostics::inspect(store);
    REQUIRE(after.live_roots == before.live_roots);
    REQUIRE(after.active_leases == before.active_leases);
    REQUIRE(after.forks == before.forks);
    REQUIRE(after.copied_pages == before.copied_pages);
    REQUIRE(after.unique_dense_pages == before.unique_dense_pages);
    auto trimmed = owner->edit();
    REQUIRE(trimmed);
    REQUIRE(trimmed->set_voxel({16, 9, 8}, color_ids::air));
    REQUIRE(trimmed->commit());
    const auto row_bounds = vw::content::occupied_bounds(*resource.read());
    REQUIRE(row_bounds);
    REQUIRE(row_bounds->min == vec3i{1, 2, 3});
    REQUIRE(row_bounds->max == vec3i{7, 2, 3});
    auto edit = owner->edit();
    REQUIRE(edit);
    REQUIRE(edit->fill(color_id{7}));
    REQUIRE(edit->commit());
    const auto filled = vw::content::occupied_bounds(*resource.read());
    REQUIRE(filled);
    REQUIRE(filled->min == vec3i{0, 0, 0});
    REQUIRE(filled->max == vec3i{16, 9, 8});
    const auto old_bounds = vw::content::occupied_bounds(original->read());
    REQUIRE(old_bounds);
    REQUIRE(old_bounds->min == vec3i{1, 2, 3});
    auto cleared = owner->edit();
    REQUIRE(cleared);
    REQUIRE(cleared->fill(color_ids::air));
    REQUIRE(cleared->commit());
    REQUIRE_FALSE(vw::content::occupied_bounds(*resource.read()));
    owner->reset();
    REQUIRE_FALSE(resource.read());
}

TEST_CASE(
    "cover payload transport stays separate from terrain clones", "[asset][model_access]"
) {
    vw::content::model_store store;
    auto draft = vw::content::model_draft::create({64, 64, 64}).value();
    REQUIRE(draft.set_voxel({1, 2, 3}, color_ids::gray[8]));
    const auto first    = store.create_dynamic(std::move(draft)).value();
    const auto resource = first.handle();
    vw::content::cover_layer payload;
    REQUIRE(payload.set({1, 2, 3}, 2));
    vw::content::chunk_volume source{resource, payload};
    source.set_boundary_air(spatial::cube::face::neg_x);
    auto terrain = source.clone_terrain();
    REQUIRE(terrain.cover_payload().empty());
    REQUIRE(terrain.read_voxels().voxel_at({1, 2, 3}) == voxel{color_ids::gray[8]});
    REQUIRE(terrain.has_boundary_slice(spatial::cube::face::neg_x));
    REQUIRE(terrain.boundary_revision() == source.boundary_revision());
    REQUIRE(source.cover_payload().form_at({1, 2, 3}) == 2);
    vw::content::chunk_volume staged{source};
    auto taken = staged.take_cover_payload();
    REQUIRE(staged.cover_payload().empty());
    REQUIRE(taken.set({1, 2, 3}, 5));
    staged.set_cover_payload(std::move(taken));
    REQUIRE(staged.cover_payload().form_at({1, 2, 3}) == 5);
    REQUIRE(source.cover_payload().form_at({1, 2, 3}) == 2);
    REQUIRE(payload.form_at({1, 2, 3}) == 2);
    REQUIRE(staged.take_cover_payload().size() == 1);
    REQUIRE(staged.take_cover_payload().empty());
}
