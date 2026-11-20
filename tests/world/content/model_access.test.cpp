#include <catch2/catch_test_macros.hpp>

import std;
import vw.core;
import vw.world.content;

using namespace vw;

static_assert(!std::is_convertible_v<vw::content::model_resource, vw::content::model*>);
static_assert(
    !std::is_convertible_v<vw::content::model_resource, std::shared_ptr<vw::content::model>>
);
static_assert(
    !std::is_constructible_v<vw::content::model_resource, std::shared_ptr<vw::content::model>>
);
static_assert(!std::is_copy_constructible_v<vw::content::model_snapshot>);
static_assert(!std::is_copy_constructible_v<vw::content::model_edit_access>);

TEST_CASE(
    "managed snapshots reuse allocator blocks while owning independent dense pages",
    "[asset][model_access]"
) {
    vw::content::model_store store;
    auto builder = store.create_builder({64, 64, 64});
    REQUIRE(builder);
    REQUIRE(builder->set_voxel({1, 2, 3}, voxel{color_ids::gray[8], material_id{3}}));
    REQUIRE(builder->set_state({1, 2, 3}, voxel_state{7}));
    auto owner = store.create_dynamic(std::move(*builder));
    REQUIRE(owner);
    auto resource = vw::content::resource_from(store, owner->reference());
    REQUIRE(resource);
    const auto source_page = resource->read().read_color_page({0, 0, 0});
    REQUIRE_FALSE(source_page.is_uniform());
    const auto before      = store.metrics();
    auto first             = resource->snapshot();
    auto second            = resource->snapshot();
    const auto first_page  = first.read().read_color_page({0, 0, 0});
    const auto second_page = second.read().read_color_page({0, 0, 0});
    REQUIRE(first_page.dense.data() != source_page.dense.data());
    REQUIRE(second_page.dense.data() != source_page.dense.data());
    REQUIRE(first_page.dense.data() != second_page.dense.data());
    REQUIRE(
        first.read().read_material_page({0, 0, 0}).dense.data() !=
        resource->read().read_material_page({0, 0, 0}).dense.data()
    );
    REQUIRE(
        first.read().read_state_page({0, 0, 0}).dense.data() !=
        resource->read().read_state_page({0, 0, 0}).dense.data()
    );
    REQUIRE(store.metrics().color_pool_allocated_bytes == before.color_pool_allocated_bytes);
    REQUIRE(store.metrics().active_leases == before.active_leases);
    auto edit = vw::content::edit_model_resource(store, *owner);
    REQUIRE(edit);
    edit->set(1, 2, 3, color_ids::air);
    REQUIRE(edit->commit());
    REQUIRE(resource->read().get_color(1, 2, 3).is_empty());
    REQUIRE(first.read().get_voxel(1, 2, 3) == voxel{color_ids::gray[8], material_id{3}});
    REQUIRE(second.read().get_state(1, 2, 3) == voxel_state{7});
}

TEST_CASE(
    "managed snapshot allocator survives store destruction and is released on a worker",
    "[asset][model_access]"
) {
    vw::content::model_snapshot snapshot;
    {
        vw::content::model_store store;
        auto builder = store.create_builder({64, 64, 64});
        REQUIRE(builder);
        REQUIRE(builder->set_voxel({1, 2, 3}, voxel{color_ids::gray[8], material_id{3}}));
        REQUIRE(builder->set_state({1, 2, 3}, voxel_state{7}));
        auto owner = store.create_dynamic(std::move(*builder));
        REQUIRE(owner);
        auto resource = vw::content::resource_from(store, owner->reference());
        REQUIRE(resource);
        snapshot = resource->snapshot();
        owner->reset();
        store.request_shutdown();
        REQUIRE(store.shutdown_ready());
    }
    bool read = false;
    std::thread worker{[held = std::move(snapshot), &read]() mutable {
        read = held.read().get_voxel(1, 2, 3) == voxel{color_ids::gray[8], material_id{3}} &&
            held.read().get_state(1, 2, 3) == voxel_state{7};
        held = vw::content::model_snapshot{};
    }};
    worker.join();
    REQUIRE(read);
}

TEST_CASE(
    "retained terrain queries all six boundary faces after its owner is removed",
    "[asset][model_access]"
) {
    vw::content::model_store store;
    auto builder = store.create_builder({64, 64, 64});
    REQUIRE(builder);
    REQUIRE(builder->fill(color_ids::gray[8]));
    auto owner = store.create_dynamic(std::move(*builder));
    REQUIRE(owner);
    auto resource = vw::content::resource_from(store, owner->reference());
    REQUIRE(resource);
    vw::content::chunk_volume staged{*resource};
    for (const spatial::cube::face face : spatial::cube::faces) {
        staged.set_boundary_slice(face, staged.read_voxels());
    }
    REQUIRE(staged.boundaries_are_solid());
    auto lease = store.acquire_read(owner->reference());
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
    vw::content::model_registry registry;
    vw::content::model_store store{registry.get_identity_pool()};
    auto builder = store.create_builder({64, 64, 64});
    REQUIRE(builder);
    REQUIRE(builder->set_voxel({1, 2, 3}, color_ids::gray[8]));
    auto owner = store.create_dynamic(std::move(*builder));
    REQUIRE(owner);
    auto resource = vw::content::resource_from(store, owner->reference());
    REQUIRE(resource);
    vw::content::chunk_volume borrowed{*resource};
    vw::content::chunk_volume staged{borrowed};
    auto lease = store.acquire_read(owner->reference());
    REQUIRE(lease);
    REQUIRE(staged.retain_voxels(std::move(*lease)));
    owner->reset();
    REQUIRE_FALSE(borrowed.read_voxels().valid());
    REQUIRE_FALSE(staged.voxel_resource().valid());
    REQUIRE(staged.read_voxels().get_color(1, 2, 3) == color_ids::gray[8]);
    REQUIRE(store.metrics().active_leases == 1);
    {
        auto terrain = staged.clone_terrain();
        REQUIRE(store.metrics().active_leases == 2);
        REQUIRE(terrain.cover_payload().empty());
        REQUIRE(terrain.read_voxels().get_color(1, 2, 3) == color_ids::gray[8]);
    }
    REQUIRE(store.metrics().active_leases == 1);
    {
        vw::content::chunk_volume copied{staged};
        REQUIRE(store.metrics().active_leases == 2);
        auto imported = vw::content::copy_model_content(store, copied.read_voxels());
        REQUIRE(imported);
        auto restored_owner = store.create_dynamic(std::move(*imported));
        REQUIRE(restored_owner);
        auto restored_resource = vw::content::resource_from(store, restored_owner->reference());
        REQUIRE(restored_resource);
        REQUIRE(copied.bind_voxels(*restored_resource));
        REQUIRE(store.metrics().active_leases == 1);
        REQUIRE(copied.read_voxels().get_color(1, 2, 3) == color_ids::gray[8]);
    }
    auto wrong_builder = store.create_builder({1, 1, 1});
    REQUIRE(wrong_builder);
    auto wrong_owner = store.create_dynamic(std::move(*wrong_builder));
    REQUIRE(wrong_owner);
    auto wrong_lease = store.acquire_read(wrong_owner->reference());
    REQUIRE(wrong_lease);
    const auto rejected = staged.retain_voxels(std::move(*wrong_lease));
    REQUIRE_FALSE(rejected);
    REQUIRE(rejected.error() == vw::content::model_error::invalid_extents);
    REQUIRE(wrong_lease->valid());
    REQUIRE(staged.read_voxels().get_color(1, 2, 3) == color_ids::gray[8]);
}

TEST_CASE(
    "terrain bridges borrow managed storage without exposing a mutable model",
    "[asset][model_access]"
) {
    vw::content::model_registry registry;
    vw::content::model_store store{registry.get_identity_pool()};
    auto staging = vw::content::create_model_resource(registry, vec3i{64, 64, 64});
    staging.edit().set(1, 2, 3, color_ids::gray[8]);
    vw::content::chunk_volume source{staging};
    source.set_boundary_air(spatial::cube::face::neg_x);
    vw::content::cover_layer payload;
    REQUIRE(payload.set({1, 2, 3}, 2));
    source.set_cover_payload(std::move(payload));
    vw::content::chunk_volume bridge{source};
    auto builder = vw::content::copy_model_content(store, staging.read());
    REQUIRE(builder);
    auto owner = store.create_dynamic(std::move(*builder));
    REQUIRE(owner);
    auto borrowed = vw::content::resource_from(store, owner->reference());
    REQUIRE(borrowed);
    REQUIRE(bridge.bind_voxels(*borrowed));
    REQUIRE(bridge.voxel_resource() == *borrowed);
    REQUIRE(bridge.read_voxels().get_color(1, 2, 3) == color_ids::gray[8]);
    REQUIRE(bridge.cover_payload().form_at({1, 2, 3}) == 2);
    REQUIRE(bridge.has_boundary_slice(spatial::cube::face::neg_x));
    REQUIRE(bridge.share_boundary() != source.share_boundary());
    REQUIRE_THROWS_AS(bridge.voxels(), std::logic_error);
    REQUIRE_THROWS_AS(std::as_const(bridge).voxels(), std::logic_error);
    REQUIRE_THROWS_AS(bridge.shared_voxels(), std::logic_error);
    REQUIRE_THROWS_AS(bridge.edit_voxels(), std::logic_error);
    REQUIRE_FALSE(bridge.bind_voxels(staging));
    REQUIRE(bridge.voxel_resource() == *borrowed);
    owner->reset();
    REQUIRE_FALSE(bridge.voxel_resource().valid());
}

TEST_CASE(
    "opaque resources preserve aliases batch revision and independent snapshots",
    "[asset][model_access]"
) {
    vw::content::model_registry registry;
    auto source       = vw::content::create_model_resource(registry, vec3i{9, 5, 3});
    const auto alias  = source;
    const auto before = source.identity();
    {
        auto edit = source.edit();
        edit.set(0, 0, 0, voxel{color_id{7}, material_id{2}});
        edit.set(8, 4, 2, voxel{color_id{9}, material_id{3}});
    }
    REQUIRE(source.identity().index == before.index);
    REQUIRE(source.identity().generation == before.generation + 1);
    REQUIRE(alias.read().get_voxel(8, 4, 2) == voxel{color_id{9}, material_id{3}});
    auto snapshot = source.snapshot();
    REQUIRE(snapshot.identity() == source.identity());
    REQUIRE(snapshot.read().revision() == source.read().revision());
    const auto weak = source.weak();
    REQUIRE(weak.lock() == source);
    auto clone = vw::content::clone_model_resource(source, registry);
    clone.edit().set_voxel(0, 0, 0, color_ids::air);
    REQUIRE(source.read().get_color(0, 0, 0) == color_id{7});
    source.edit().fill(color_ids::air);
    REQUIRE(snapshot.read().get_color(0, 0, 0) == color_id{7});
    REQUIRE(snapshot.read().get_color(8, 4, 2) == color_id{9});
}

TEST_CASE(
    "opaque snapshots survive all resource handles and weak expiration", "[asset][model_access]"
) {
    vw::content::model_registry registry;
    vw::content::model_snapshot held;
    vw::content::weak_model_resource weak;
    {
        auto source = vw::content::create_model_resource(registry, vec3i{1, 1, 1});
        source.edit().fill(color_id{7});
        weak = source.weak();
        held = source.snapshot();
    }
    REQUIRE(weak.expired());
    REQUIRE(held.valid());
    REQUIRE(held.read().size() == vec3i{1, 1, 1});
    REQUIRE(held.read().get_color(0, 0, 0) == color_id{7});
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
    vw::content::model_registry registry;
    const voxel_catalog types;
    vw::content::model_library library{
        registry, types, root.path, vw::content::model_library_mode::editor_legacy
    };
    auto source = vw::content::create_model_resource(registry, vec3i{4, 5, 6});
    {
        auto edit = source.edit();
        edit.set_voxel(1, 2, 3, color_ids::green[4]);
        edit.set_pivot({1.0F, 2.0F, 3.0F});
    }
    const vw::content::asset_ref ref{"models/resource.voxm"};
    library.adopt_resource(ref, source);
    REQUIRE(library.find_resource(ref) == source);
    const auto cached = library.load_resource(ref);
    REQUIRE(cached.has_value());
    REQUIRE(*cached == source);
    REQUIRE(library.save_resource(ref, source).has_value());
    library.forget(ref);
    REQUIRE_FALSE(library.find_resource(ref));
    auto loaded = library.load_resource(ref);
    REQUIRE(loaded.has_value());
    REQUIRE(loaded->read().size() == source.read().size());
    REQUIRE(loaded->read().get_color(1, 2, 3) == color_ids::green[4]);
    REQUIRE(loaded->read().pivot() == vec3f{1.0F, 2.0F, 3.0F});
    REQUIRE(loaded->key() != source.key());
    loaded->edit().set_voxel(1, 2, 3, color_ids::air);
    REQUIRE(source.read().get_color(1, 2, 3) == color_ids::green[4]);
}
TEST_CASE(
    "managed resources borrow identities and snapshots survive store destruction",
    "[asset][model_access]"
) {
    vw::content::model_resource borrowed;
    vw::content::weak_model_resource weak;
    vw::content::model_snapshot snapshot;
    {
        vw::content::model_registry registry;
        vw::content::model_store store{registry.get_identity_pool()};
        auto legacy  = vw::content::create_model_resource(registry, vec3i{1, 1, 1});
        auto builder = store.create_builder({9, 2, 1}, 3);
        REQUIRE(builder);
        REQUIRE(builder->set_voxel({8, 1, 0}, voxel{color_id{9}, material_id{3}}));
        REQUIRE(builder->set_state({8, 1, 0}, voxel_state{7}));
        REQUIRE(builder->set_pivot({2, 1, 0}));
        auto owner = store.create_dynamic(std::move(*builder));
        REQUIRE(owner);
        auto resource = vw::content::resource_from(store, owner->reference());
        REQUIRE(resource);
        borrowed = *resource;
        weak     = borrowed.weak();
        REQUIRE(borrowed.managed());
        REQUIRE(borrowed.identity().index != legacy.identity().index);
        REQUIRE(borrowed.reference() == owner->reference());
        REQUIRE_THROWS_AS(borrowed.edit(), std::logic_error);
        const auto identity = borrowed.identity();
        snapshot            = borrowed.snapshot();
        auto edit           = vw::content::edit_model_resource(store, *owner);
        REQUIRE(edit);
        REQUIRE(store.validate_owner(*owner).error() == vw::content::model_error::busy_writer);
        edit->set(8, 1, 0, color_ids::air);
        REQUIRE(edit->commit());
        REQUIRE(borrowed.identity().index == identity.index);
        REQUIRE(borrowed.identity().generation == identity.generation + 1);
        REQUIRE(snapshot.read().get_color(8, 1, 0) == color_id{9});
        REQUIRE(snapshot.read().get_state(8, 1, 0) == voxel_state{7});
        REQUIRE(snapshot.read().world_units_per_voxel() == 3);
        REQUIRE(snapshot.read().pivot() == vec3f{2, 1, 0});
        REQUIRE(borrowed.read().is_empty(8, 1, 0));
        owner->reset();
        REQUIRE_FALSE(borrowed);
        REQUIRE(weak.expired());
    }
    REQUIRE_FALSE(borrowed.valid());
    REQUIRE_FALSE(borrowed.read().valid());
    REQUIRE_FALSE(weak.lock());
    REQUIRE(snapshot.read().get_voxel(8, 1, 0) == voxel{color_id{9}, material_id{3}});
}

TEST_CASE(
    "managed edits abort all writes after an invalid operation", "[asset][model_access]"
) {
    vw::content::model_store store;
    auto builder = store.create_builder({2, 1, 1});
    REQUIRE(builder);
    auto owner = store.create_dynamic(std::move(*builder));
    REQUIRE(owner);
    auto resource = vw::content::resource_from(store, owner->reference());
    REQUIRE(resource);
    const auto identity = resource->identity();
    {
        auto uncommitted = vw::content::edit_model_resource(store, *owner);
        REQUIRE(uncommitted);
        uncommitted->set(0, 0, 0, color_id{7});
    }
    REQUIRE(resource->read().is_empty(0, 0, 0));
    REQUIRE(resource->identity() == identity);
    auto edit = vw::content::edit_model_resource(store, *owner);
    REQUIRE(edit);
    edit->set(0, 0, 0, color_id{9});
    edit->set(9, 0, 0, color_id{7});
    REQUIRE(edit->commit().error() == vw::content::model_error::invalid_position);
    REQUIRE(resource->read().is_empty(0, 0, 0));
    REQUIRE(resource->identity() == identity);
    REQUIRE(store.validate_owner(*owner));
}

TEST_CASE(
    "managed keys distinguish stores and recycled slots", "[asset][model_access]"
) {
    vw::content::model_store first;
    vw::content::model_store second;
    auto a = first.create_builder({1, 1, 1});
    auto b = second.create_builder({1, 1, 1});
    REQUIRE(a);
    REQUIRE(b);
    auto owner_a = first.create_dynamic(std::move(*a));
    auto owner_b = second.create_dynamic(std::move(*b));
    REQUIRE(owner_a);
    REQUIRE(owner_b);
    auto ra = vw::content::resource_from(first, owner_a->reference());
    auto rb = vw::content::resource_from(second, owner_b->reference());
    REQUIRE(ra);
    REQUIRE(rb);
    REQUIRE(ra->key() != rb->key());
    const auto old_key = ra->key();
    owner_a->reset();
    auto c = first.create_builder({1, 1, 1});
    REQUIRE(c);
    auto owner_c = first.create_dynamic(std::move(*c));
    REQUIRE(owner_c);
    auto rc = vw::content::resource_from(first, owner_c->reference());
    REQUIRE(rc);
    REQUIRE(rc->key() != old_key);
    REQUIRE_FALSE(ra->valid());
}

TEST_CASE(
    "runtime library publishes shared immutable content separately from editable copies",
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
            "vw_static_library_{}", std::chrono::steady_clock::now().time_since_epoch().count()
        )
    };
    vw::content::model_registry registry;
    const voxel_catalog types;
    vw::content::model_library library{registry, types, root.path};
    auto source = vw::content::create_model_resource(registry, vec3i{3, 2, 1});
    source.edit().set(1, 1, 0, color_ids::green[4]);
    const vw::content::asset_ref ref{"models/static.voxm"};
    REQUIRE(library.save_resource(ref, source));
    auto first  = library.load_resource(ref);
    auto second = library.load_resource(ref);
    REQUIRE(first);
    REQUIRE(second);
    REQUIRE(*first == *second);
    REQUIRE(first->managed());
    REQUIRE(first->reference().kind == vw::content::model_kind::static_asset);
    REQUIRE_THROWS_AS(first->edit(), std::logic_error);
    auto editable = library.load_editable_resource(ref);
    REQUIRE(editable);
    REQUIRE_FALSE(editable->managed());
    editable->edit().set(1, 1, 0, color_ids::air);
    REQUIRE(first->read().get_color(1, 1, 0) == color_ids::green[4]);
    REQUIRE(library.save_resource(ref, *first));
    const auto old_key = first->key();
    library.forget(ref);
    REQUIRE_FALSE(library.find_resource(ref));
    REQUIRE(first->valid());
    auto reloaded = library.load_resource(ref);
    REQUIRE(reloaded);
    REQUIRE(reloaded->key() != old_key);
    REQUIRE(reloaded->read().get_color(1, 1, 0) == color_ids::green[4]);
    library.adopt_resource(ref, source);
    source.edit().fill(color_ids::air);
    REQUIRE(library.find_resource(ref).read().get_color(1, 1, 0) == color_ids::green[4]);
}

TEST_CASE(
    "borrowed publication metadata survives slot growth and rejects removed generations",
    "[asset][model_access]"
) {
    vw::content::model_store store;
    auto builder = store.create_builder({1, 1, 1});
    REQUIRE(builder);
    REQUIRE(builder->set_voxel({0, 0, 0}, color_id{7}));
    auto owner = store.create_dynamic(std::move(*builder));
    REQUIRE(owner);
    auto resource = vw::content::resource_from(store, owner->reference());
    REQUIRE(resource);
    const auto alias    = *resource;
    const auto identity = alias.identity();
    const auto key      = alias.key();
    auto lease          = store.acquire_read(owner->reference());
    REQUIRE(lease);
    auto edit = vw::content::edit_model_resource(store, *owner);
    REQUIRE(edit);
    edit->set(0, 0, 0, color_id{9});
    REQUIRE(edit->commit());
    REQUIRE(alias.read().get_color(0, 0, 0) == color_id{9});
    REQUIRE(alias.read().revision() == 2);
    REQUIRE(alias.identity().index == identity.index);
    REQUIRE(alias.identity().generation == identity.generation + 1);
    REQUIRE(alias.key() == key);
    REQUIRE(lease->view().get_color(0, 0, 0) == color_id{7});
    std::vector<vw::content::dynamic_model_owner> owners;
    owners.reserve(256);
    for (uint32 index = 0; index < 256; ++index) {
        auto next = store.create_builder({1, 1, 1});
        REQUIRE(next);
        auto next_owner = store.create_dynamic(std::move(*next));
        REQUIRE(next_owner);
        owners.push_back(std::move(*next_owner));
    }
    REQUIRE(alias.read().get_color(0, 0, 0) == color_id{9});
    const auto weak = alias.weak();
    owner->reset();
    REQUIRE_FALSE(alias.valid());
    REQUIRE_FALSE(alias.read().valid());
    REQUIRE_FALSE(alias.identity().is_valid());
    REQUIRE(alias.key() == 0);
    REQUIRE(weak.expired());
    auto replacement = store.create_builder({1, 1, 1});
    REQUIRE(replacement);
    auto replacement_owner = store.create_dynamic(std::move(*replacement));
    REQUIRE(replacement_owner);
    REQUIRE_FALSE(alias.valid());
    REQUIRE_FALSE(weak.lock());
    auto current = vw::content::resource_from(store, replacement_owner->reference());
    REQUIRE(current);
    auto moved = std::move(*current);
    REQUIRE(moved.valid());
    REQUIRE_FALSE(current->valid());
    store.request_shutdown();
    REQUIRE_FALSE(moved.valid());
    REQUIRE_FALSE(moved.read().valid());
    REQUIRE_FALSE(moved.identity().is_valid());
    REQUIRE(moved.key() == 0);
}

TEST_CASE(
    "borrowed static publication metadata expires when its scope resets", "[asset][model_access]"
) {
    vw::content::model_store store;
    auto scope = store.create_scope();
    REQUIRE(scope);
    auto builder = store.create_builder({1, 1, 1});
    REQUIRE(builder);
    REQUIRE(builder->fill(color_id{7}));
    auto id = store.publish_static(std::move(*builder), *scope);
    REQUIRE(id);
    auto resource = vw::content::resource_from(store, vw::content::model_ref{*id});
    REQUIRE(resource);
    const auto weak = resource->weak();
    REQUIRE(resource->read().get_color(0, 0, 0) == color_id{7});
    scope->reset();
    REQUIRE_FALSE(resource->valid());
    REQUIRE_FALSE(resource->read().valid());
    REQUIRE_FALSE(resource->identity().is_valid());
    REQUIRE(resource->key() == 0);
    REQUIRE(weak.expired());
}

TEST_CASE(
    "managed occupied bounds read retained pages without publishing or copying content",
    "[asset][model_access][model_document]"
) {
    vw::content::model_store store;
    auto builder = store.create_builder({17, 10, 9});
    REQUIRE(builder);
    REQUIRE(builder->set_voxel({1, 2, 3}, color_id{7}));
    REQUIRE(builder->set_voxel({7, 2, 3}, color_id{7}));
    REQUIRE(builder->set_voxel({16, 9, 8}, color_id{9}));
    auto owner = store.create_dynamic(std::move(*builder));
    REQUIRE(owner);
    auto resource = vw::content::resource_from(store, owner->reference());
    REQUIRE(resource);
    auto original = store.acquire_read(owner->reference());
    REQUIRE(original);
    const auto before = store.metrics();
    for (uint32 repeat = 0; repeat < 16; ++repeat) {
        const auto bounds = vw::content::occupied_bounds(*resource);
        REQUIRE(bounds);
        REQUIRE(bounds->min == vec3i{1, 2, 3});
        REQUIRE(bounds->max == vec3i{16, 9, 8});
        const auto from_view = vw::content::occupied_bounds(original->view());
        REQUIRE(from_view);
        REQUIRE(from_view->min == bounds->min);
        REQUIRE(from_view->max == bounds->max);
    }
    const auto after = store.metrics();
    REQUIRE(after.live_roots == before.live_roots);
    REQUIRE(after.active_leases == before.active_leases);
    REQUIRE(after.deep_clones == before.deep_clones);
    REQUIRE(after.forks == before.forks);
    REQUIRE(after.copied_pages == before.copied_pages);
    REQUIRE(after.unique_dense_pages == before.unique_dense_pages);
    auto trimmed = vw::content::edit_model_resource(store, *owner);
    REQUIRE(trimmed);
    trimmed->set_voxel({16, 9, 8}, color_ids::air);
    REQUIRE(trimmed->commit());
    const auto row_bounds = vw::content::occupied_bounds(*resource);
    REQUIRE(row_bounds);
    REQUIRE(row_bounds->min == vec3i{1, 2, 3});
    REQUIRE(row_bounds->max == vec3i{7, 2, 3});
    auto edit = vw::content::edit_model_resource(store, *owner);
    REQUIRE(edit);
    edit->fill(color_id{7});
    REQUIRE(edit->commit());
    const auto filled = vw::content::occupied_bounds(*resource);
    REQUIRE(filled);
    REQUIRE(filled->min == vec3i{0, 0, 0});
    REQUIRE(filled->max == vec3i{16, 9, 8});
    const auto old_bounds = vw::content::occupied_bounds(original->view());
    REQUIRE(old_bounds);
    REQUIRE(old_bounds->min == vec3i{1, 2, 3});
    auto cleared = vw::content::edit_model_resource(store, *owner);
    REQUIRE(cleared);
    cleared->fill(color_ids::air);
    REQUIRE(cleared->commit());
    REQUIRE_FALSE(vw::content::occupied_bounds(*resource));
    REQUIRE_FALSE(vw::content::occupied_bounds(vw::content::content_read_view{}));
    owner->reset();
    REQUIRE_FALSE(vw::content::occupied_bounds(*resource));
}

TEST_CASE(
    "cover payload transport stays separate from terrain clones", "[asset][model_access]"
) {
    vw::content::model_registry registry;
    auto resource = vw::content::create_model_resource(registry, {64, 64, 64});
    resource.edit().set({1, 2, 3}, color_ids::gray[8]);
    vw::content::cover_layer payload;
    REQUIRE(payload.set({1, 2, 3}, 2));
    vw::content::chunk_volume source{resource, payload};
    source.set_boundary_air(spatial::cube::face::neg_x);
    auto terrain = source.clone_terrain();
    REQUIRE(terrain.cover_payload().empty());
    REQUIRE(terrain.read_voxels().get_voxel({1, 2, 3}) == voxel{color_ids::gray[8]});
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
