#include <catch2/catch_test_macros.hpp>

import std;
import vw.core;

using namespace vw;

namespace {

auto make_builder(
    vw::content::model_store& store, vec3i size = {9, 9, 9}
) -> vw::content::model_builder {
    auto result = store.create_builder(size, 16);
    REQUIRE(result.has_value());
    return std::move(*result);
}

auto seed_channels(
    vw::content::model_builder& builder
) -> void {
    REQUIRE(builder.set_voxel({0, 0, 0}, {color_id{3}, material_id{4}}));
    REQUIRE(builder.set_voxel({1, 0, 0}, {color_id{5}, material_id{6}}));
    REQUIRE(builder.set_state({0, 0, 0}, voxel_state{7}));
    REQUIRE(builder.set_state({1, 0, 0}, voxel_state{8}));
    REQUIRE(builder.set_pivot({2.5F, -3.0F, 4.0F}));
}

auto make_owner(
    vw::content::model_store& store
) -> vw::content::dynamic_model_owner {
    auto builder = make_builder(store);
    seed_channels(builder);
    auto owner = store.create_dynamic(std::move(builder));
    REQUIRE(owner.has_value());
    REQUIRE_FALSE(builder.valid());
    return std::move(*owner);
}

}  // namespace

static_assert(!std::is_copy_constructible_v<vw::content::model_builder>);
static_assert(!std::is_copy_constructible_v<vw::content::resource_scope>);
static_assert(!std::is_copy_constructible_v<vw::content::dynamic_model_owner>);
static_assert(!std::is_copy_constructible_v<vw::content::model_read_lease>);
static_assert(!std::is_copy_constructible_v<vw::content::model_edit_session>);
static_assert(std::is_trivially_copyable_v<vw::content::content_read_view>);
static_assert(!std::is_convertible_v<vw::content::static_model_id, vw::content::dynamic_model_id>);

TEST_CASE(
    "model store publishes an entire prepared edit batch", "[model][store][transaction]"
) {
    vw::content::model_store store;
    auto first      = make_owner(store);
    auto second     = make_owner(store);
    auto old_first  = store.acquire_read(first.reference());
    auto old_second = store.acquire_read(second.reference());
    REQUIRE(old_first);
    REQUIRE(old_second);
    auto first_edit  = store.begin_edit(first);
    auto second_edit = store.begin_edit(second);
    REQUIRE(first_edit);
    REQUIRE(second_edit);
    REQUIRE(first_edit->set_voxel({0, 0, 0}, color_id{9}));
    REQUIRE(second_edit->set_voxel({1, 0, 0}, color_ids::air));
    REQUIRE(first_edit->read().get_color(0, 0, 0) == color_id{9});
    REQUIRE(store.read(first.reference())->get_color(0, 0, 0) == color_id{3});
    std::array edits{std::move(*first_edit), std::move(*second_edit)};
    const auto before = store.metrics();
    REQUIRE(store.commit(edits));
    CHECK(store.read(first.reference())->get_color(0, 0, 0) == color_id{9});
    CHECK(store.read(second.reference())->get_color(1, 0, 0).is_empty());
    CHECK(store.read(second.reference())->get_state(1, 0, 0) == voxel_state{});
    CHECK(store.read(first.reference())->revision() == old_first->view().revision() + 1);
    CHECK(store.read(second.reference())->revision() == old_second->view().revision() + 1);
    CHECK(old_first->view().get_color(0, 0, 0) == color_id{3});
    CHECK(old_second->view().get_color(1, 0, 0) == color_id{5});
    CHECK(store.metrics().commits == before.commits + 2);
    CHECK(store.metrics().active_sessions == 0);
}

TEST_CASE(
    "a canceled edit rejects a whole model batch before publication", "[model][store][transaction]"
) {
    vw::content::model_store store;
    auto first        = make_owner(store);
    auto second       = make_owner(store);
    const auto before = *store.read(first.reference());
    auto first_edit   = store.begin_edit(first);
    auto second_edit  = store.begin_edit(second);
    REQUIRE(first_edit);
    REQUIRE(second_edit);
    REQUIRE(first_edit->set_voxel({0, 0, 0}, color_id{9}));
    REQUIRE(second_edit->set_voxel({0, 0, 0}, color_id{9}));
    std::array edits{std::move(*first_edit), std::move(*second_edit)};
    second.reset();
    const auto committed = store.metrics().commits;
    REQUIRE(store.commit(edits).error() == vw::content::model_error::canceled);
    CHECK(store.read(first.reference())->revision() == before.revision());
    CHECK(store.read(first.reference())->get_color(0, 0, 0) == color_id{3});
    CHECK(store.metrics().commits == committed);
    CHECK(store.metrics().active_sessions == 0);
    CHECK_FALSE(edits[0].valid());
    CHECK_FALSE(edits[1].valid());
}

TEST_CASE(
    "model batches reject foreign stores and retain single edit behavior",
    "[model][store][transaction]"
) {
    vw::content::model_store first_store;
    vw::content::model_store second_store;
    auto first       = make_owner(first_store);
    auto second      = make_owner(second_store);
    auto first_edit  = first_store.begin_edit(first);
    auto second_edit = second_store.begin_edit(second);
    REQUIRE(first_edit);
    REQUIRE(second_edit);
    REQUIRE(first_edit->set_voxel({0, 0, 0}, color_id{9}));
    REQUIRE(second_edit->set_voxel({0, 0, 0}, color_id{9}));
    std::array edits{std::move(*first_edit), std::move(*second_edit)};
    REQUIRE(first_store.commit(edits).error() == vw::content::model_error::wrong_store);
    CHECK(first_store.read(first.reference())->get_color(0, 0, 0) == color_id{3});
    CHECK(second_store.read(second.reference())->get_color(0, 0, 0) == color_id{3});
    CHECK(first_store.metrics().active_sessions == 0);
    CHECK(second_store.metrics().active_sessions == 0);
    REQUIRE(first_store.commit(std::span<vw::content::model_edit_session>{}));
    auto one = first_store.begin_edit(first);
    REQUIRE(one);
    REQUIRE(one->set_state({0, 0, 0}, voxel_state{9}));
    std::array single{std::move(*one)};
    REQUIRE(first_store.commit(single));
    CHECK(first_store.read(first.reference())->get_state(0, 0, 0) == voxel_state{9});
}

TEST_CASE(
    "model store validates builders before allocating content", "[model][store]"
) {
    vw::content::model_store store;
    for (const vec3i size :
         {vec3i{0, 1, 1}, vec3i{-1, 8, 8}, vec3i{65, 1, 1}, vec3i{1, 65, 1}, vec3i{1, 1, 65}}) {
        REQUIRE(store.create_builder(size).error() == vw::content::model_error::invalid_extents);
    }
    REQUIRE(store.create_builder({1, 1, 1}, 0).error() == vw::content::model_error::invalid_units);
    REQUIRE(store.create_builder({1, 1, 1}, -1).error() == vw::content::model_error::invalid_units);
    auto builder = make_builder(store, {1, 1, 1});
    REQUIRE(
        builder.set_voxel({1, 0, 0}, color_id{3}).error() ==
        vw::content::model_error::invalid_position
    );
    REQUIRE(
        builder.set_state({0, -1, 0}, voxel_state{2}).error() ==
        vw::content::model_error::invalid_position
    );
    REQUIRE(
        builder.set_pivot({std::numeric_limits<float32>::infinity(), 0, 0}).error() ==
        vw::content::model_error::invalid_pivot
    );
    vw::content::model_builder moved{std::move(builder)};
    REQUIRE_FALSE(builder.valid());
    REQUIRE(builder.fill(color_id{2}).error() == vw::content::model_error::invalid_handle);
    REQUIRE(moved.fill(color_id{9}));
}

TEST_CASE(
    "static scope removal retires immutable versions until their leases leave", "[model][store]"
) {
    vw::content::model_store store;
    auto scope = store.create_scope();
    REQUIRE(scope);
    auto builder = make_builder(store);
    seed_channels(builder);
    auto id = store.publish_static(std::move(builder), *scope);
    REQUIRE(id);
    auto lease = store.acquire_read(*id);
    REQUIRE(lease);
    const auto view = lease->view();
    REQUIRE(view.revision() == 1);
    REQUIRE(view.world_units_per_voxel() == 16);
    REQUIRE(view.pivot() == vec3f{2.5F, -3.0F, 4.0F});
    REQUIRE(view.get_state({0, 0, 0}) == voxel_state{7});
    scope->reset();
    REQUIRE(store.acquire_read(*id).error() == vw::content::model_error::stale_handle);
    REQUIRE(view.get_voxel({1, 0, 0}) == voxel{color_id{5}, material_id{6}});
    REQUIRE(store.metrics().live_roots == 1);
    lease->reset();
    REQUIRE(store.metrics().live_roots == 0);
}

TEST_CASE(
    "model IDs reject foreign stores even when both slots and generations collide", "[model][store]"
) {
    vw::content::model_store first;
    vw::content::model_store second;
    auto a = make_owner(first);
    auto b = make_owner(second);
    REQUIRE(a.id().slot == b.id().slot);
    REQUIRE(a.id().generation == b.id().generation);
    REQUIRE(a.id().store_identity != b.id().store_identity);
    REQUIRE(first.acquire_read(b.reference()).error() == vw::content::model_error::wrong_store);
    REQUIRE(first.begin_edit(b).error() == vw::content::model_error::wrong_store);
    REQUIRE(first.acquire_read({}).error() == vw::content::model_error::invalid_handle);
    auto builder = make_builder(first);
    auto scope   = second.create_scope();
    REQUIRE(scope);
    REQUIRE(
        first.publish_static(std::move(builder), *scope).error() ==
        vw::content::model_error::wrong_store
    );
    REQUIRE(builder.valid());
    REQUIRE(
        second.create_dynamic(std::move(builder)).error() == vw::content::model_error::wrong_store
    );
    REQUIRE(builder.valid());
}

TEST_CASE(
    "dynamic edits keep old leases and detach dense channels once", "[model][store]"
) {
    vw::content::model_store store;
    auto owner = make_owner(store);
    auto old   = store.acquire_read(owner.reference());
    REQUIRE(old);
    const auto before           = old->view();
    const auto color_address    = before.read_color_page({0, 0, 0}).dense.data();
    const auto material_address = before.read_material_page({0, 0, 0}).dense.data();
    const auto state_address    = before.read_state_page({0, 0, 0}).dense.data();
    REQUIRE(color_address);
    REQUIRE(material_address);
    REQUIRE(state_address);
    auto edit = store.begin_edit(owner);
    REQUIRE(edit);
    REQUIRE(store.begin_edit(owner).error() == vw::content::model_error::busy_writer);
    REQUIRE(edit->set_state({0, 0, 0}, voxel_state{9}));
    REQUIRE(edit->set_state({1, 0, 0}, voxel_state{10}));
    REQUIRE(edit->cow_copied_pages() == std::array<uint64, 3>{0, 0, 1});
    REQUIRE(edit->commit() == 2);
    REQUIRE(edit->commit().error() == vw::content::model_error::closed_session);
    REQUIRE(
        edit->set_state({0, 0, 0}, voxel_state{1}).error() ==
        vw::content::model_error::closed_session
    );
    auto next = store.acquire_read(owner.reference());
    REQUIRE(next);
    REQUIRE(next->view().read_color_page({0, 0, 0}).dense.data() == color_address);
    REQUIRE(next->view().read_material_page({0, 0, 0}).dense.data() == material_address);
    REQUIRE(next->view().read_state_page({0, 0, 0}).dense.data() != state_address);
    REQUIRE(before.get_state({0, 0, 0}) == voxel_state{7});
    REQUIRE(next->view().get_state({0, 0, 0}) == voxel_state{9});
    REQUIRE(store.metrics().copied_pages == std::array<uint64, 3>{0, 0, 1});
    auto color_edit = store.begin_edit(owner);
    REQUIRE(color_edit);
    REQUIRE(color_edit->set_voxel({0, 0, 0}, {color_id{11}, material_id{4}}));
    REQUIRE(color_edit->set_voxel({1, 0, 0}, {color_id{12}, material_id{6}}));
    REQUIRE(color_edit->cow_copied_pages() == std::array<uint64, 3>{1, 0, 1});
    REQUIRE(color_edit->commit() == 3);
    auto material_edit = store.begin_edit(owner);
    REQUIRE(material_edit);
    REQUIRE(material_edit->set_voxel({0, 0, 0}, {color_id{11}, material_id{13}}));
    REQUIRE(material_edit->set_voxel({1, 0, 0}, {color_id{12}, material_id{14}}));
    REQUIRE(material_edit->cow_copied_pages() == std::array<uint64, 3>{0, 1, 0});
    material_edit->abort();
    REQUIRE(store.acquire_read(owner.reference())->view().revision() == 3);
}

TEST_CASE(
    "aborted sessions leave published content and revision untouched", "[model][store]"
) {
    vw::content::model_store store;
    auto owner = make_owner(store);
    {
        auto edit = store.begin_edit(owner);
        REQUIRE(edit);
        REQUIRE(edit->fill(color_id{99}));
        REQUIRE(edit->set_pivot({9, 8, 7}));
    }
    auto lease = store.acquire_read(owner.reference());
    REQUIRE(lease);
    REQUIRE(lease->view().revision() == 1);
    REQUIRE(lease->view().get_color({0, 0, 0}) == color_id{3});
    REQUIRE(lease->view().pivot() == vec3f{2.5F, -3.0F, 4.0F});
    REQUIRE(store.metrics().active_sessions == 0);
}

TEST_CASE(
    "owner removal cancels sessions without freeing their private pages prematurely",
    "[model][store]"
) {
    vw::content::model_store store;
    auto owner       = make_owner(store);
    const auto stale = owner.reference();
    auto lease       = store.acquire_read(stale);
    REQUIRE(lease);
    auto edit = store.begin_edit(owner);
    REQUIRE(edit);
    REQUIRE(edit->set_voxel({0, 0, 0}, {color_id{17}, material_id{18}}));
    owner.reset();
    REQUIRE(
        edit->set_state({0, 0, 0}, voxel_state{4}).error() == vw::content::model_error::canceled
    );
    REQUIRE(edit->commit().error() == vw::content::model_error::canceled);
    REQUIRE(store.metrics().active_sessions == 1);
    auto replacement = make_owner(store);
    REQUIRE(replacement.id().slot == stale.slot);
    REQUIRE(replacement.id().generation > stale.generation);
    REQUIRE(store.acquire_read(stale).error() == vw::content::model_error::stale_handle);
    REQUIRE(lease->view().get_color({0, 0, 0}) == color_id{3});
    edit->abort();
    REQUIRE(store.metrics().active_sessions == 0);
    REQUIRE(store.acquire_read(replacement.reference())->view().revision() == 1);
}

TEST_CASE(
    "deep clone and resize preserve channels units and author pivot", "[model][store]"
) {
    vw::content::model_store store;
    auto owner  = make_owner(store);
    auto source = store.acquire_read(owner.reference());
    REQUIRE(source);
    auto clone = store.clone(owner.reference());
    REQUIRE(clone);
    auto cloned_owner = store.create_dynamic(std::move(*clone));
    REQUIRE(cloned_owner);
    auto cloned = store.acquire_read(cloned_owner->reference());
    REQUIRE(cloned);
    REQUIRE(
        cloned->view().read_color_page({0, 0, 0}).dense.data() !=
        source->view().read_color_page({0, 0, 0}).dense.data()
    );
    REQUIRE(
        cloned->view().read_material_page({0, 0, 0}).dense.data() !=
        source->view().read_material_page({0, 0, 0}).dense.data()
    );
    REQUIRE(
        cloned->view().read_state_page({0, 0, 0}).dense.data() !=
        source->view().read_state_page({0, 0, 0}).dense.data()
    );
    auto resized = store.resize_copy(owner.reference(), {17, 13, 11}, {7, 3, 2});
    REQUIRE(resized);
    auto enlarged_owner = store.create_dynamic(std::move(*resized));
    REQUIRE(enlarged_owner);
    auto enlarged = store.acquire_read(enlarged_owner->reference());
    REQUIRE(enlarged);
    REQUIRE(enlarged->view().world_units_per_voxel() == 16);
    REQUIRE(enlarged->view().pivot() == vec3f{9.5F, 0.0F, 6.0F});
    REQUIRE(enlarged->view().get_voxel({7, 3, 2}) == voxel{color_id{3}, material_id{4}});
    REQUIRE(enlarged->view().get_state({7, 3, 2}) == voxel_state{7});
    REQUIRE(enlarged->view().get_color({16, 12, 10}).is_empty());
    REQUIRE(
        store.resize_copy(owner.reference(), {1, 1, 1}, {}).error() ==
        vw::content::model_error::data_loss
    );
    REQUIRE(
        store.resize_copy(owner.reference(), {9, 9, 9}, {std::numeric_limits<int32>::max(), 0, 0})
            .error() == vw::content::model_error::data_loss
    );
    REQUIRE(
        store.resize_copy(owner.reference(), {9, 9, 9}, {std::numeric_limits<int32>::min(), 0, 0})
            .error() == vw::content::model_error::data_loss
    );
    auto shrunk = store.resize_copy(owner.reference(), {2, 1, 1}, {});
    REQUIRE(shrunk);
}

TEST_CASE(
    "worker views survive commits removal slot reuse and shutdown until controller ACK",
    "[model][store]"
) {
    vw::content::model_store store;
    auto owner = make_owner(store);
    auto lease = store.acquire_read(owner.reference());
    REQUIRE(lease);
    const auto view = lease->view();
    std::atomic<bool> started{false};
    std::atomic<bool> stop{false};
    std::atomic<bool> correct{true};
    std::atomic<bool> shutdown_requested{false};
    std::atomic<bool> read_after_shutdown{false};
    std::jthread worker{[&](std::stop_token token) {
        const auto matches = [&]() -> bool {
            return view.get_voxel({0, 0, 0}) == voxel{color_id{3}, material_id{4}} &&
                view.get_state({0, 0, 0}) == voxel_state{7} &&
                view.scan_fill() == vw::content::model_fill::mixed;
        };
        started.store(true, std::memory_order_release);
        while (!stop.load(std::memory_order_acquire) && !token.stop_requested()) {
            if (!matches()) {
                correct.store(false, std::memory_order_relaxed);
            }
            if (shutdown_requested.load(std::memory_order_acquire)) {
                if (!matches()) {
                    correct.store(false, std::memory_order_relaxed);
                }
                read_after_shutdown.store(true, std::memory_order_release);
            }
        }
    }};
    while (!started.load(std::memory_order_acquire))
        std::this_thread::yield();
    for (uint32 i = 0; i < 200; ++i) {
        auto edit = store.begin_edit(owner);
        REQUIRE(edit);
        REQUIRE(
            edit->set_voxel({0, 0, 0}, {color_id{static_cast<uint8>(10 + i % 90)}, material_id{4}})
        );
        REQUIRE(edit->commit() == i + 2);
    }
    owner.reset();
    auto replacement = make_owner(store);
    store.request_shutdown();
    REQUIRE_FALSE(store.shutdown_ready());
    shutdown_requested.store(true, std::memory_order_release);
    while (!read_after_shutdown.load(std::memory_order_acquire))
        std::this_thread::yield();
    stop.store(true, std::memory_order_release);
    worker.join();
    REQUIRE(correct.load());
    REQUIRE(read_after_shutdown.load());
    replacement.reset();
    lease->reset();
    REQUIRE(store.shutdown_ready());
}

TEST_CASE(
    "controller shutdown drains builders sessions handles and acknowledged readers",
    "[model][store]"
) {
    vw::content::model_store store;
    auto owner = make_owner(store);
    auto lease = store.acquire_read(owner.reference());
    auto edit  = store.begin_edit(owner);
    REQUIRE(lease);
    REQUIRE(edit);
    auto builder = make_builder(store, {16, 16, 16});
    std::atomic<bool> begun{false};
    std::atomic<bool> finish{false};
    std::atomic<bool> valid{true};
    std::jthread worker{[&](std::stop_token token) {
        begun.store(true, std::memory_order_release);
        while (!finish.load(std::memory_order_acquire) && !token.stop_requested())
            std::this_thread::yield();
        if (token.stop_requested())
            return;
        for (int32 z = 0; z < 16; ++z)
            for (int32 y = 0; y < 16; ++y)
                for (int32 x = 0; x < 16; ++x) {
                    if (!builder.set_voxel({x, y, z}, color_id{19}))
                        valid.store(false);
                }
    }};
    while (!begun.load(std::memory_order_acquire))
        std::this_thread::yield();
    store.request_shutdown();
    REQUIRE_FALSE(store.shutdown_ready());
    REQUIRE(store.create_builder({1, 1, 1}).error() == vw::content::model_error::closing);
    REQUIRE(store.create_scope().error() == vw::content::model_error::closing);
    REQUIRE(store.acquire_read(owner.reference()).error() == vw::content::model_error::closing);
    REQUIRE(edit->commit().error() == vw::content::model_error::closing);
    REQUIRE(edit->fill(color_id{3}).error() == vw::content::model_error::closing);
    REQUIRE(lease->view().get_color({0, 0, 0}) == color_id{3});
    finish.store(true, std::memory_order_release);
    worker.join();
    REQUIRE(valid.load());
    REQUIRE(store.create_dynamic(std::move(builder)).error() == vw::content::model_error::closing);
    REQUIRE(builder.valid());
    owner.reset();
    edit->abort();
    lease->reset();
    REQUIRE_FALSE(store.shutdown_ready());
    builder = {};
    REQUIRE(store.shutdown_ready());
}

TEST_CASE(
    "thousands of instances borrow one static root without copies", "[model][store]"
) {
    vw::content::model_store store;
    auto scope = store.create_scope();
    REQUIRE(scope);
    auto builder = make_builder(store);
    seed_channels(builder);
    auto id = store.publish_static(std::move(builder), *scope);
    REQUIRE(id);
    std::vector<vw::content::model_read_lease> readers;
    readers.reserve(3000);
    for (uint32 i = 0; i < 3000; ++i) {
        auto lease = store.acquire_read(*id);
        REQUIRE(lease);
        readers.push_back(std::move(*lease));
    }
    const auto metrics = store.metrics();
    REQUIRE(metrics.live_roots == 1);
    REQUIRE(metrics.active_leases == 3000);
    REQUIRE(metrics.unique_dense_pages == std::array<uint64, 3>{1, 1, 1});
    REQUIRE(metrics.forks == 0);
    REQUIRE(metrics.color_pool_allocated_bytes > 0);
    REQUIRE(metrics.color_pool_metadata_bytes > 0);
    scope->reset();
    REQUIRE(readers.back().view().get_color({0, 0, 0}) == color_id{3});
    readers.clear();
    REQUIRE(store.metrics().live_roots == 0);
}

TEST_CASE(
    "private worker preparation is adopted only after controller acknowledgement", "[model][store]"
) {
    vw::content::model_store store;
    auto builder = make_builder(store, {17, 17, 17});
    std::atomic<bool> correct{true};
    std::jthread worker{[&] {
        for (int32 z = 0; z < 17; ++z)
            for (int32 y = 0; y < 17; ++y)
                for (int32 x = 0; x < 17; ++x) {
                    const auto index = x + 17 * y + 289 * z;
                    const voxel value{
                        color_id{static_cast<uint8>(1 + index % 200)},
                        material_id{static_cast<uint8>(1 + index % 50)}
                    };
                    const voxel_state state{static_cast<uint8>(1 + index % 127)};
                    if (!builder.set_voxel({x, y, z}, value) ||
                        !builder.set_state({x, y, z}, state))
                        correct.store(false);
                }
        if (!builder.set_pivot({3.5F, -2.0F, 9.0F}))
            correct.store(false);
    }};
    worker.join();
    REQUIRE(correct.load());
    auto owner = store.create_dynamic(std::move(builder));
    REQUIRE(owner);
    REQUIRE_FALSE(builder.valid());
    auto read = store.acquire_read(owner->reference());
    REQUIRE(read);
    const auto view = read->view();
    REQUIRE(view.world_units_per_voxel() == 16);
    REQUIRE(view.pivot() == vec3f{3.5F, -2.0F, 9.0F});
    for (int32 z = 0; z < 17; ++z)
        for (int32 y = 0; y < 17; ++y)
            for (int32 x = 0; x < 17; ++x) {
                const auto index = x + 17 * y + 289 * z;
                REQUIRE(
                    view.get_voxel({x, y, z}) ==
                    voxel{
                        color_id{static_cast<uint8>(1 + index % 200)},
                        material_id{static_cast<uint8>(1 + index % 50)}
                    }
                );
                REQUIRE(
                    view.get_state({x, y, z}) == voxel_state{static_cast<uint8>(1 + index % 127)}
                );
            }
}

TEST_CASE(
    "runtime RAII moves preserve sole registrations and live edits", "[model][store]"
) {
    vw::content::model_store store;
    auto owner     = make_owner(store);
    const auto ref = owner.reference();
    auto edit      = store.begin_edit(owner);
    REQUIRE(edit);
    vw::content::model_edit_session moved_edit{std::move(*edit)};
    vw::content::dynamic_model_owner moved_owner{std::move(owner)};
    REQUIRE_FALSE(edit->valid());
    REQUIRE_FALSE(owner.valid());
    REQUIRE(moved_owner.reference() == ref);
    REQUIRE(moved_edit.set_state({0, 0, 0}, voxel_state{19}));
    REQUIRE(moved_edit.commit() == 2);
    auto lease = store.acquire_read(ref);
    REQUIRE(lease);
    vw::content::model_read_lease moved_lease{std::move(*lease)};
    REQUIRE_FALSE(lease->valid());
    REQUIRE(moved_lease.view().get_state({0, 0, 0}) == voxel_state{19});
    auto scope = store.create_scope();
    REQUIRE(scope);
    auto builder = make_builder(store);
    auto id      = store.publish_static(std::move(builder), *scope);
    REQUIRE(id);
    vw::content::resource_scope moved_scope{std::move(*scope)};
    REQUIRE_FALSE(scope->valid());
    moved_scope.reset();
    REQUIRE(store.acquire_read(*id).error() == vw::content::model_error::stale_handle);
    REQUIRE(store.metrics().active_handles == 1);
    REQUIRE(store.metrics().active_leases == 1);
    REQUIRE(store.metrics().active_sessions == 0);
}

TEST_CASE(
    "partial edge padding and negative resize preserve all three channels", "[model][store]"
) {
    vw::content::model_store store;
    auto builder = make_builder(store);
    REQUIRE(builder.set_voxel({8, 8, 8}, {color_id{13}, material_id{14}}));
    REQUIRE(builder.set_state({8, 8, 8}, voxel_state{15}));
    REQUIRE(builder.set_pivot({8, 8, 8}));
    auto owner = store.create_dynamic(std::move(builder));
    REQUIRE(owner);
    auto lease = store.acquire_read(owner->reference());
    REQUIRE(lease);
    const auto view = lease->view();
    REQUIRE(view.read_color_page({1, 1, 1}).dense[511] == color_id{});
    REQUIRE(view.read_material_page({1, 1, 1}).dense[511] == material_id{});
    REQUIRE(view.read_state_page({1, 1, 1}).dense[511] == voxel_state{});
    auto resized = store.resize_copy(owner->reference(), {1, 1, 1}, {-8, -8, -8});
    REQUIRE(resized);
    auto small = store.create_dynamic(std::move(*resized));
    REQUIRE(small);
    auto read = store.acquire_read(small->reference());
    REQUIRE(read);
    REQUIRE(read->view().get_voxel({0, 0, 0}) == voxel{color_id{13}, material_id{14}});
    REQUIRE(read->view().get_state({0, 0, 0}) == voxel_state{15});
    REQUIRE(read->view().pivot() == vec3f{});
}

TEST_CASE(
    "many model and session removals preserve swap-pop registries", "[model][store]"
) {
    vw::content::model_store store;
    std::vector<vw::content::dynamic_model_owner> owners;
    std::vector<vw::content::model_edit_session> sessions;
    owners.reserve(1000);
    sessions.reserve(1000);
    for (uint32 i = 0; i < 1000; ++i) {
        auto builder = make_builder(store, {1, 1, 1});
        REQUIRE(builder.fill(color_id{static_cast<uint8>(1 + i % 200)}));
        auto owner = store.create_dynamic(std::move(builder));
        REQUIRE(owner);
        owners.push_back(std::move(*owner));
        auto edit = store.begin_edit(owners.back());
        REQUIRE(edit);
        sessions.push_back(std::move(*edit));
    }
    for (uint32 i = 0; i < 1000; i += 2) {
        owners[i].reset();
        sessions[i].abort();
    }
    for (uint32 i = 1; i < 1000; i += 2) {
        REQUIRE(sessions[i].set_voxel({0, 0, 0}, color_id{201}));
        REQUIRE(sessions[i].commit() == 2);
        REQUIRE(
            store.acquire_read(owners[i].reference())->view().get_color({0, 0, 0}) == color_id{201}
        );
    }
    REQUIRE(store.metrics().published_models == 500);
    REQUIRE(store.metrics().active_sessions == 0);
    owners.clear();
    REQUIRE(store.metrics().live_roots == 0);
}

TEST_CASE(
    "retained model versions restore as new revisions without copying payload",
    "[model][store][model_document]"
) {
    vw::content::model_store store;
    auto owner     = make_owner(store);
    const auto ref = owner.reference();
    auto original  = store.acquire_read(ref);
    REQUIRE(original);
    auto retained = original->retain();
    REQUIRE(retained);
    auto edit = store.begin_edit(owner);
    REQUIRE(edit);
    REQUIRE(edit->set_voxel({0, 0, 0}, {color_id{11}, material_id{12}}));
    REQUIRE(edit->set_state({0, 0, 0}, voxel_state{13}));
    REQUIRE(edit->set_pivot({14.0F, 15.0F, 16.0F}));
    REQUIRE(edit->commit() == 2);
    auto changed = store.acquire_read(ref);
    REQUIRE(changed);
    const auto copies = store.metrics().copied_pages;
    const auto dense  = store.metrics().unique_dense_pages;
    REQUIRE(store.restore(owner, *original) == 3);
    REQUIRE(owner.reference() == ref);
    REQUIRE(store.metrics().copied_pages == copies);
    REQUIRE(store.metrics().unique_dense_pages == dense);
    REQUIRE(store.metrics().deep_clones == 0);
    auto restored = store.acquire_read(ref);
    REQUIRE(restored);
    REQUIRE(restored->view().get_voxel({0, 0, 0}) == voxel{color_id{3}, material_id{4}});
    REQUIRE(restored->view().get_state({0, 0, 0}) == voxel_state{7});
    REQUIRE(restored->view().pivot() == vec3f{2.5F, -3.0F, 4.0F});
    REQUIRE(original->view().revision() == 1);
    REQUIRE(changed->view().revision() == 2);
    REQUIRE(changed->view().get_state({0, 0, 0}) == voxel_state{13});
    REQUIRE(store.restore(owner, *changed) == 4);
    REQUIRE(store.acquire_read(ref)->view().pivot() == vec3f{14.0F, 15.0F, 16.0F});
    owner.reset();
    REQUIRE_FALSE(store.acquire_read(ref));
    auto forked = store.fork(*retained);
    REQUIRE(forked);
    REQUIRE(forked->set_state({0, 0, 0}, voxel_state{19}));
    auto independent = store.create_dynamic(std::move(*forked));
    REQUIRE(independent);
    REQUIRE(independent->reference() != ref);
    REQUIRE(
        store.acquire_read(independent->reference())->view().get_state({0, 0, 0}) == voxel_state{19}
    );
    REQUIRE(retained->view().get_state({0, 0, 0}) == voxel_state{7});
}

TEST_CASE(
    "model version restoration validates ownership writer shape and shutdown",
    "[model][store][model_document]"
) {
    vw::content::model_store foreign;
    auto foreign_owner   = make_owner(foreign);
    auto foreign_version = foreign.acquire_read(foreign_owner.reference());
    REQUIRE(foreign_version);
    vw::content::model_store store;
    auto owner   = make_owner(store);
    auto version = store.acquire_read(owner.reference());
    REQUIRE(version);
    vw::content::model_read_lease empty;
    REQUIRE(empty.retain().error() == vw::content::model_error::invalid_handle);
    REQUIRE(store.fork(empty).error() == vw::content::model_error::invalid_handle);
    REQUIRE(store.fork(*foreign_version).error() == vw::content::model_error::wrong_store);
    REQUIRE(
        store.restore(owner, *foreign_version).error() == vw::content::model_error::wrong_store
    );
    auto edit = store.begin_edit(owner);
    REQUIRE(edit);
    REQUIRE(store.restore(owner, *version).error() == vw::content::model_error::busy_writer);
    edit->abort();
    auto different_size = make_builder(store, {8, 9, 9});
    REQUIRE(
        store.restore(owner, std::move(different_size)).error() ==
        vw::content::model_error::invalid_extents
    );
    REQUIRE(different_size.valid());
    auto different_units = store.create_builder({9, 9, 9}, 1);
    REQUIRE(different_units);
    REQUIRE(
        store.restore(owner, std::move(*different_units)).error() ==
        vw::content::model_error::invalid_units
    );
    REQUIRE(different_units->valid());
    REQUIRE(store.acquire_read(owner.reference())->view().revision() == 1);
    REQUIRE(version->view().get_state({0, 0, 0}) == voxel_state{7});
    store.request_shutdown();
    REQUIRE(version->retain().error() == vw::content::model_error::closing);
    REQUIRE(store.fork(*version).error() == vw::content::model_error::closing);
    REQUIRE(store.restore(owner, *version).error() == vw::content::model_error::closing);
    REQUIRE(version->view().revision() == 1);
}
