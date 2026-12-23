#include <catch2/catch_test_macros.hpp>

import std;
import vw.core;

using namespace vw;

namespace {

template <typename T>
auto page_identity(
    const vw::content::voxel_channel_view<T>& channel
) -> const void* {
    if (channel.coded != nullptr) {
        return channel.coded;
    }
    return channel.dense.data();
}

auto make_draft(
    vec3i size = {9, 9, 9}
) -> vw::content::model_draft {
    auto result = vw::content::model_draft::create(size, 16);
    REQUIRE(result.has_value());
    return std::move(*result);
}

auto seed_channels(
    vw::content::model_draft& draft
) -> void {
    REQUIRE(draft.set_voxel({0, 0, 0}, {color_id{3}, material_id{4}}));
    REQUIRE(draft.set_voxel({1, 0, 0}, {color_id{5}, material_id{6}}));
    REQUIRE(draft.set_state({0, 0, 0}, voxel_state{7}));
    REQUIRE(draft.set_state({1, 0, 0}, voxel_state{8}));
    REQUIRE(draft.set_pivot({2.5F, -3.0F, 4.0F}));
}

auto make_owner(
    vw::content::model_store& store
) -> vw::content::model_owner {
    auto draft = make_draft();
    seed_channels(draft);
    auto owner = store.create_dynamic(std::move(draft));
    REQUIRE(owner.has_value());
    REQUIRE_FALSE(draft.valid());
    return std::move(*owner);
}

}  // namespace

static_assert(!std::is_copy_constructible_v<vw::content::model_draft>);
static_assert(!std::is_copy_constructible_v<vw::content::model_scope>);
static_assert(!std::is_copy_constructible_v<vw::content::model_owner>);
static_assert(!std::is_copy_constructible_v<vw::content::model_snapshot>);
static_assert(!std::is_copy_constructible_v<vw::content::model_edit>);
static_assert(std::is_trivially_copyable_v<vw::content::model_view>);

TEST_CASE(
    "model store publishes an entire prepared edit batch", "[model][store][transaction]"
) {
    vw::content::model_store store;
    auto first      = make_owner(store);
    auto second     = make_owner(store);
    auto old_first  = first.handle().snapshot();
    auto old_second = second.handle().snapshot();
    REQUIRE(old_first);
    REQUIRE(old_second);
    auto first_edit  = first.edit();
    auto second_edit = second.edit();
    REQUIRE(first_edit);
    REQUIRE(second_edit);
    REQUIRE(first_edit->set_voxel({0, 0, 0}, color_id{9}));
    REQUIRE(second_edit->set_voxel({1, 0, 0}, color_ids::air));
    REQUIRE(first_edit->read().voxel_at({0, 0, 0}).color == color_id{9});
    REQUIRE(first.handle().read()->voxel_at({0, 0, 0}).color == color_id{3});
    std::array edits{std::move(*first_edit), std::move(*second_edit)};
    const auto before = ::vw::content::model_diagnostics::inspect(store);
    REQUIRE(store.commit(edits));
    CHECK(first.handle().read()->voxel_at({0, 0, 0}).color == color_id{9});
    CHECK(second.handle().read()->voxel_at({1, 0, 0}).color.is_empty());
    CHECK(second.handle().read()->state_at({1, 0, 0}) == voxel_state{});
    CHECK(first.handle().read()->revision() == old_first->read().revision() + 1);
    CHECK(second.handle().read()->revision() == old_second->read().revision() + 1);
    CHECK(old_first->read().voxel_at({0, 0, 0}).color == color_id{3});
    CHECK(old_second->read().voxel_at({1, 0, 0}).color == color_id{5});
    CHECK(::vw::content::model_diagnostics::inspect(store).commits == before.commits + 2);
    CHECK(::vw::content::model_diagnostics::inspect(store).active_sessions == 0);
}

TEST_CASE(
    "a canceled edit rejects a whole model batch before publication", "[model][store][transaction]"
) {
    vw::content::model_store store;
    auto first        = make_owner(store);
    auto second       = make_owner(store);
    const auto before = *first.handle().read();
    auto first_edit   = first.edit();
    auto second_edit  = second.edit();
    REQUIRE(first_edit);
    REQUIRE(second_edit);
    REQUIRE(first_edit->set_voxel({0, 0, 0}, color_id{9}));
    REQUIRE(second_edit->set_voxel({0, 0, 0}, color_id{9}));
    std::array edits{std::move(*first_edit), std::move(*second_edit)};
    second.reset();
    const auto committed = ::vw::content::model_diagnostics::inspect(store).commits;
    REQUIRE(store.commit(edits).error() == vw::content::model_error::canceled);
    CHECK(first.handle().read()->revision() == before.revision());
    CHECK(first.handle().read()->voxel_at({0, 0, 0}).color == color_id{3});
    CHECK(::vw::content::model_diagnostics::inspect(store).commits == committed);
    CHECK(::vw::content::model_diagnostics::inspect(store).active_sessions == 0);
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
    auto first_edit  = first.edit();
    auto second_edit = second.edit();
    REQUIRE(first_edit);
    REQUIRE(second_edit);
    REQUIRE(first_edit->set_voxel({0, 0, 0}, color_id{9}));
    REQUIRE(second_edit->set_voxel({0, 0, 0}, color_id{9}));
    std::array edits{std::move(*first_edit), std::move(*second_edit)};
    REQUIRE(first_store.commit(edits).error() == vw::content::model_error::wrong_store);
    CHECK(first.handle().read()->voxel_at({0, 0, 0}).color == color_id{3});
    CHECK(second.handle().read()->voxel_at({0, 0, 0}).color == color_id{3});
    CHECK(::vw::content::model_diagnostics::inspect(first_store).active_sessions == 0);
    CHECK(::vw::content::model_diagnostics::inspect(second_store).active_sessions == 0);
    REQUIRE(first_store.commit(std::span<vw::content::model_edit>{}));
    auto one = first.edit();
    REQUIRE(one);
    REQUIRE(one->set_state({0, 0, 0}, voxel_state{9}));
    std::array single{std::move(*one)};
    REQUIRE(first_store.commit(single));
    CHECK(first.handle().read()->state_at({0, 0, 0}) == voxel_state{9});
}

TEST_CASE(
    "model store validates drafts before allocating content", "[model][store]"
) {
    vw::content::model_store store;
    for (const vec3i size :
         {vec3i{0, 1, 1}, vec3i{-1, 8, 8}, vec3i{65, 1, 1}, vec3i{1, 65, 1}, vec3i{1, 1, 65}}) {
        REQUIRE(
            vw::content::model_draft::create(size).error() ==
            vw::content::model_error::invalid_extents
        );
    }
    REQUIRE(
        vw::content::model_draft::create({1, 1, 1}, 0).error() ==
        vw::content::model_error::invalid_units
    );
    REQUIRE(
        vw::content::model_draft::create({1, 1, 1}, -1).error() ==
        vw::content::model_error::invalid_units
    );
    auto draft = make_draft({1, 1, 1});
    REQUIRE(
        draft.set_voxel({1, 0, 0}, color_id{3}).error() ==
        vw::content::model_error::invalid_position
    );
    REQUIRE(
        draft.set_state({0, -1, 0}, voxel_state{2}).error() ==
        vw::content::model_error::invalid_position
    );
    REQUIRE(
        draft.set_pivot({std::numeric_limits<float32>::infinity(), 0, 0}).error() ==
        vw::content::model_error::invalid_pivot
    );
    vw::content::model_draft moved{std::move(draft)};
    REQUIRE_FALSE(draft.valid());
    REQUIRE(draft.fill(color_id{2}).error() == vw::content::model_error::invalid_handle);
    REQUIRE(moved.fill(color_id{9}));
}

TEST_CASE(
    "static scope removal retires immutable versions until their leases leave", "[model][store]"
) {
    vw::content::model_store store;
    auto scope = store.create_scope();
    REQUIRE(scope);
    auto draft = make_draft();
    seed_channels(draft);
    auto id = store.publish_static(*scope, std::move(draft));
    REQUIRE(id);
    auto lease = id->snapshot();
    REQUIRE(lease);
    const auto view = lease->read();
    REQUIRE(view.revision() == 1);
    REQUIRE(view.world_units_per_voxel() == 16);
    REQUIRE(view.pivot() == vec3f{2.5F, -3.0F, 4.0F});
    REQUIRE(view.state_at({0, 0, 0}) == voxel_state{7});
    scope->reset();
    REQUIRE(id->snapshot().error() == vw::content::model_error::stale_handle);
    REQUIRE(view.voxel_at({1, 0, 0}) == voxel{color_id{5}, material_id{6}});
    REQUIRE(::vw::content::model_diagnostics::inspect(store).live_roots == 1);
    lease->reset();
    REQUIRE(::vw::content::model_diagnostics::inspect(store).live_roots == 0);
}

TEST_CASE(
    "model IDs reject foreign stores even when both slots and generations collide", "[model][store]"
) {
    vw::content::model_store first;
    vw::content::model_store second;
    auto a = make_owner(first);
    auto b = make_owner(second);
    REQUIRE(a.handle().id() != b.handle().id());
    REQUIRE(first.validate_owner(b).error() == vw::content::model_error::wrong_store);
    REQUIRE(vw::content::model{}.snapshot().error() == vw::content::model_error::invalid_handle);
    auto draft = make_draft();
    auto scope = second.create_scope();
    REQUIRE(scope);
    REQUIRE(
        first.publish_static(*scope, std::move(draft)).error() ==
        vw::content::model_error::wrong_store
    );
    REQUIRE(draft.valid());
    REQUIRE(second.create_dynamic(std::move(draft)));
    REQUIRE_FALSE(draft.valid());
}

TEST_CASE(
    "dynamic edits keep old leases and detach dense channels once", "[model][store]"
) {
    vw::content::model_store store;
    auto owner = make_owner(store);
    auto old   = owner.handle().snapshot();
    REQUIRE(old);
    const auto before           = old->read();
    const auto color_address    = page_identity(before.page_at({0, 0, 0}).colors);
    const auto material_address = page_identity(before.page_at({0, 0, 0}).materials);
    const auto state_address    = page_identity(before.page_at({0, 0, 0}).states);
    REQUIRE(color_address);
    REQUIRE(material_address);
    REQUIRE(state_address);
    auto edit = owner.edit();
    REQUIRE(edit);
    REQUIRE(owner.edit().error() == vw::content::model_error::busy_writer);
    REQUIRE(edit->set_state({0, 0, 0}, voxel_state{9}));
    REQUIRE(edit->set_state({1, 0, 0}, voxel_state{10}));
    REQUIRE(
        ::vw::content::model_diagnostics::copied_pages(*edit) == std::array<uint64, 3>{0, 0, 1}
    );
    REQUIRE(edit->commit() == 2);
    REQUIRE(edit->commit().error() == vw::content::model_error::closed_session);
    REQUIRE(
        edit->set_state({0, 0, 0}, voxel_state{1}).error() ==
        vw::content::model_error::closed_session
    );
    auto next = owner.handle().snapshot();
    REQUIRE(next);
    REQUIRE(page_identity(next->read().page_at({0, 0, 0}).colors) == color_address);
    REQUIRE(page_identity(next->read().page_at({0, 0, 0}).materials) == material_address);
    REQUIRE(page_identity(next->read().page_at({0, 0, 0}).states) != state_address);
    REQUIRE(before.state_at({0, 0, 0}) == voxel_state{7});
    REQUIRE(next->read().state_at({0, 0, 0}) == voxel_state{9});
    REQUIRE(
        ::vw::content::model_diagnostics::inspect(store).copied_pages ==
        std::array<uint64, 3>{0, 0, 1}
    );
    auto color_edit = owner.edit();
    REQUIRE(color_edit);
    REQUIRE(color_edit->set_voxel({0, 0, 0}, {color_id{11}, material_id{4}}));
    REQUIRE(color_edit->set_voxel({1, 0, 0}, {color_id{12}, material_id{6}}));
    REQUIRE(
        ::vw::content::model_diagnostics::copied_pages(*color_edit) ==
        std::array<uint64, 3>{1, 0, 1}
    );
    REQUIRE(color_edit->commit() == 3);
    auto material_edit = owner.edit();
    REQUIRE(material_edit);
    REQUIRE(material_edit->set_voxel({0, 0, 0}, {color_id{11}, material_id{13}}));
    REQUIRE(material_edit->set_voxel({1, 0, 0}, {color_id{12}, material_id{14}}));
    REQUIRE(
        ::vw::content::model_diagnostics::copied_pages(*material_edit) ==
        std::array<uint64, 3>{0, 1, 0}
    );
    material_edit->abort();
    REQUIRE(owner.handle().snapshot()->read().revision() == 3);
}

TEST_CASE(
    "aborted sessions leave published content and revision untouched", "[model][store]"
) {
    vw::content::model_store store;
    auto owner = make_owner(store);
    {
        auto edit = owner.edit();
        REQUIRE(edit);
        REQUIRE(edit->fill(color_id{99}));
        REQUIRE(edit->set_pivot({9, 8, 7}));
    }
    auto lease = owner.handle().snapshot();
    REQUIRE(lease);
    REQUIRE(lease->read().revision() == 1);
    REQUIRE(lease->read().voxel_at({0, 0, 0}).color == color_id{3});
    REQUIRE(lease->read().pivot() == vec3f{2.5F, -3.0F, 4.0F});
    REQUIRE(::vw::content::model_diagnostics::inspect(store).active_sessions == 0);
}

TEST_CASE(
    "owner removal cancels sessions without freeing their private pages prematurely",
    "[model][store]"
) {
    vw::content::model_store store;
    auto owner       = make_owner(store);
    const auto stale = owner.handle();
    auto lease       = stale.snapshot();
    REQUIRE(lease);
    auto edit = owner.edit();
    REQUIRE(edit);
    REQUIRE(edit->set_voxel({0, 0, 0}, {color_id{17}, material_id{18}}));
    owner.reset();
    REQUIRE(
        edit->set_state({0, 0, 0}, voxel_state{4}).error() == vw::content::model_error::canceled
    );
    REQUIRE(edit->commit().error() == vw::content::model_error::canceled);
    REQUIRE(::vw::content::model_diagnostics::inspect(store).active_sessions == 1);
    auto replacement = make_owner(store);
    REQUIRE(replacement.handle().id() != stale.id());
    REQUIRE(stale.snapshot().error() == vw::content::model_error::stale_handle);
    REQUIRE(lease->read().voxel_at({0, 0, 0}).color == color_id{3});
    edit->abort();
    REQUIRE(::vw::content::model_diagnostics::inspect(store).active_sessions == 0);
    REQUIRE(replacement.handle().snapshot()->read().revision() == 1);
}

TEST_CASE(
    "deep clone and resize preserve channels units and author pivot", "[model][store]"
) {
    vw::content::model_store store;
    auto owner  = make_owner(store);
    auto source = owner.handle().snapshot();
    REQUIRE(source);
    auto clone = vw::content::copy_draft(source->read());
    REQUIRE(clone);
    auto cloned_owner = store.create_dynamic(std::move(*clone));
    REQUIRE(cloned_owner);
    auto cloned = cloned_owner->handle().snapshot();
    REQUIRE(cloned);
    REQUIRE(
        page_identity(cloned->read().page_at({0, 0, 0}).colors) !=
        page_identity(source->read().page_at({0, 0, 0}).colors)
    );
    REQUIRE(
        page_identity(cloned->read().page_at({0, 0, 0}).materials) !=
        page_identity(source->read().page_at({0, 0, 0}).materials)
    );
    REQUIRE(
        page_identity(cloned->read().page_at({0, 0, 0}).states) !=
        page_identity(source->read().page_at({0, 0, 0}).states)
    );
    auto resized = vw::content::resized(source->read(), {7, 3, 2}, {1, 1, 0});
    REQUIRE(resized);
    auto enlarged_owner = store.create_dynamic(std::move(*resized));
    REQUIRE(enlarged_owner);
    auto enlarged = enlarged_owner->handle().snapshot();
    REQUIRE(enlarged);
    REQUIRE(enlarged->read().world_units_per_voxel() == 16);
    REQUIRE(enlarged->read().pivot() == vec3f{9.5F, 0.0F, 6.0F});
    REQUIRE(enlarged->read().voxel_at({7, 3, 2}) == voxel{color_id{3}, material_id{4}});
    REQUIRE(enlarged->read().state_at({7, 3, 2}) == voxel_state{7});
    REQUIRE(enlarged->read().voxel_at({16, 12, 10}).color.is_empty());
    REQUIRE(
        vw::content::resized(source->read(), {std::numeric_limits<int32>::max(), 0, 0}, {})
            .error() == vw::content::model_error::invalid_extents
    );
    REQUIRE(
        vw::content::resized(source->read(), {std::numeric_limits<int32>::min(), 0, 0}, {})
            .error() == vw::content::model_error::invalid_extents
    );
    auto shrunk = vw::content::resized(source->read(), {}, {-7, -8, -8});
    REQUIRE(shrunk);
}

TEST_CASE(
    "worker views survive commits removal slot reuse and shutdown until controller ACK",
    "[model][store]"
) {
    auto store = std::make_unique<vw::content::model_store>();
    auto owner = make_owner(*store);
    auto lease = owner.handle().snapshot();
    REQUIRE(lease);
    const auto view = lease->read();
    std::atomic<bool> started{false};
    std::atomic<bool> stop{false};
    std::atomic<bool> correct{true};
    std::atomic<bool> shutdown_requested{false};
    std::atomic<bool> read_after_shutdown{false};
    std::jthread worker{[&](std::stop_token token) {
        const auto matches = [&]() -> bool {
            return view.voxel_at({0, 0, 0}) == voxel{color_id{3}, material_id{4}} &&
                view.state_at({0, 0, 0}) == voxel_state{7} &&
                vw::content::scan_fill(view) == vw::content::model_fill::mixed;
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
        auto edit = owner.edit();
        REQUIRE(edit);
        REQUIRE(
            edit->set_voxel({0, 0, 0}, {color_id{static_cast<uint8>(10 + i % 90)}, material_id{4}})
        );
        REQUIRE(edit->commit() == i + 2);
    }
    owner.reset();
    auto replacement = make_owner(*store);
    store.reset();

    shutdown_requested.store(true, std::memory_order_release);
    while (!read_after_shutdown.load(std::memory_order_acquire))
        std::this_thread::yield();
    stop.store(true, std::memory_order_release);
    worker.join();
    REQUIRE(correct.load());
    REQUIRE(read_after_shutdown.load());
    replacement.reset();
    lease->reset();
}

TEST_CASE(
    "controller shutdown drains drafts sessions handles and acknowledged readers", "[model][store]"
) {
    auto store = std::make_unique<vw::content::model_store>();
    auto owner = make_owner(*store);
    auto lease = owner.handle().snapshot();
    auto edit  = owner.edit();
    REQUIRE(lease);
    REQUIRE(edit);
    auto draft = make_draft({16, 16, 16});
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
                    if (!draft.set_voxel({x, y, z}, color_id{19}))
                        valid.store(false);
                }
    }};
    while (!begun.load(std::memory_order_acquire))
        std::this_thread::yield();
    const auto handle = owner.handle();
    store.reset();

    REQUIRE(vw::content::model_draft::create({1, 1, 1}));

    REQUIRE(handle.snapshot().error() == vw::content::model_error::stale_handle);
    REQUIRE(edit->commit().error() == vw::content::model_error::closing);
    REQUIRE(edit->fill(color_id{3}).error() == vw::content::model_error::closing);
    REQUIRE(lease->read().voxel_at({0, 0, 0}).color == color_id{3});
    finish.store(true, std::memory_order_release);
    worker.join();
    REQUIRE(valid.load());
    vw::content::model_store replacement;
    REQUIRE_FALSE(handle.valid());
    REQUIRE(replacement.create_dynamic(std::move(draft)));
    REQUIRE_FALSE(draft.valid());
    owner.reset();
    edit->abort();
    lease->reset();
}

TEST_CASE(
    "thousands of instances borrow one static root without copies", "[model][store]"
) {
    vw::content::model_store store;
    auto scope = store.create_scope();
    REQUIRE(scope);
    auto draft = make_draft();
    seed_channels(draft);
    auto id = store.publish_static(*scope, std::move(draft));
    REQUIRE(id);
    std::vector<vw::content::model_snapshot> readers;
    readers.reserve(3000);
    for (uint32 i = 0; i < 3000; ++i) {
        auto lease = id->snapshot();
        REQUIRE(lease);
        readers.push_back(std::move(*lease));
    }
    const auto metrics = ::vw::content::model_diagnostics::inspect(store);
    REQUIRE(metrics.live_roots == 1);
    REQUIRE(metrics.active_leases == 3000);
    REQUIRE(metrics.unique_dense_pages == std::array<uint64, 3>{1, 1, 1});
    REQUIRE(metrics.forks == 0);
    REQUIRE(metrics.color_pool_allocated_bytes > 0);
    REQUIRE(metrics.color_pool_metadata_bytes > 0);
    scope->reset();
    REQUIRE(readers.back().read().voxel_at({0, 0, 0}).color == color_id{3});
    readers.clear();
    REQUIRE(::vw::content::model_diagnostics::inspect(store).live_roots == 0);
}

TEST_CASE(
    "private worker preparation is adopted only after controller acknowledgement", "[model][store]"
) {
    vw::content::model_store store;
    auto draft = make_draft({17, 17, 17});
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
                    if (!draft.set_voxel({x, y, z}, value) || !draft.set_state({x, y, z}, state))
                        correct.store(false);
                }
        if (!draft.set_pivot({3.5F, -2.0F, 9.0F}))
            correct.store(false);
    }};
    worker.join();
    REQUIRE(correct.load());
    auto owner = store.create_dynamic(std::move(draft));
    REQUIRE(owner);
    REQUIRE_FALSE(draft.valid());
    auto read = owner->handle().snapshot();
    REQUIRE(read);
    const auto view = read->read();
    REQUIRE(view.world_units_per_voxel() == 16);
    REQUIRE(view.pivot() == vec3f{3.5F, -2.0F, 9.0F});
    for (int32 z = 0; z < 17; ++z)
        for (int32 y = 0; y < 17; ++y)
            for (int32 x = 0; x < 17; ++x) {
                const auto index = x + 17 * y + 289 * z;
                REQUIRE(
                    view.voxel_at({x, y, z}) ==
                    voxel{
                        color_id{static_cast<uint8>(1 + index % 200)},
                        material_id{static_cast<uint8>(1 + index % 50)}
                    }
                );
                REQUIRE(
                    view.state_at({x, y, z}) == voxel_state{static_cast<uint8>(1 + index % 127)}
                );
            }
}

TEST_CASE(
    "runtime RAII moves preserve sole registrations and live edits", "[model][store]"
) {
    vw::content::model_store store;
    auto owner     = make_owner(store);
    const auto ref = owner.handle();
    auto edit      = owner.edit();
    REQUIRE(edit);
    vw::content::model_edit moved_edit{std::move(*edit)};
    vw::content::model_owner moved_owner{std::move(owner)};
    REQUIRE_FALSE(edit->valid());
    REQUIRE_FALSE(owner.valid());
    REQUIRE(moved_owner.handle() == ref);
    REQUIRE(moved_edit.set_state({0, 0, 0}, voxel_state{19}));
    REQUIRE(moved_edit.commit() == 2);
    auto lease = ref.snapshot();
    REQUIRE(lease);
    vw::content::model_snapshot moved_lease{std::move(*lease)};
    REQUIRE_FALSE(lease->valid());
    REQUIRE(moved_lease.read().state_at({0, 0, 0}) == voxel_state{19});
    auto scope = store.create_scope();
    REQUIRE(scope);
    auto draft = make_draft();
    auto id    = store.publish_static(*scope, std::move(draft));
    REQUIRE(id);
    vw::content::model_scope moved_scope{std::move(*scope)};
    REQUIRE_FALSE(scope->valid());
    moved_scope.reset();
    REQUIRE(id->snapshot().error() == vw::content::model_error::stale_handle);
    REQUIRE(::vw::content::model_diagnostics::inspect(store).active_handles == 1);
    REQUIRE(::vw::content::model_diagnostics::inspect(store).active_leases == 1);
    REQUIRE(::vw::content::model_diagnostics::inspect(store).active_sessions == 0);
}

TEST_CASE(
    "partial edge padding and negative resize preserve all three channels", "[model][store]"
) {
    vw::content::model_store store;
    auto draft = make_draft({10, 9, 9});
    REQUIRE(draft.set_voxel({8, 8, 8}, {color_id{13}, material_id{14}}));
    REQUIRE(draft.set_state({8, 8, 8}, voxel_state{15}));
    REQUIRE(draft.set_pivot({8, 8, 8}));
    auto owner = store.create_dynamic(std::move(draft));
    REQUIRE(owner);
    auto lease = owner->handle().snapshot();
    REQUIRE(lease);
    const auto view = lease->read();
    const auto edge = view.page_at({1, 1, 1});
    REQUIRE(edge.extent == vec3i{2, 1, 1});
    REQUIRE_FALSE(edge.colors.is_uniform());
    REQUIRE_FALSE(edge.materials.is_uniform());
    REQUIRE_FALSE(edge.states.is_uniform());
    REQUIRE(edge.colors.at(511) == color_id{});
    REQUIRE(edge.materials.at(511) == material_id{});
    REQUIRE(edge.states.at(511) == voxel_state{});
    auto resized = vw::content::resized(view, {-8, -8, -8}, {-1, 0, 0});
    REQUIRE(resized);
    auto small = store.create_dynamic(std::move(*resized));
    REQUIRE(small);
    auto read = small->handle().snapshot();
    REQUIRE(read);
    REQUIRE(read->read().voxel_at({0, 0, 0}) == voxel{color_id{13}, material_id{14}});
    REQUIRE(read->read().state_at({0, 0, 0}) == voxel_state{15});
    REQUIRE(read->read().pivot() == vec3f{});
}

TEST_CASE(
    "many model and session removals preserve swap-pop registries", "[model][store]"
) {
    vw::content::model_store store;
    std::vector<vw::content::model_owner> owners;
    std::vector<vw::content::model_edit> sessions;
    owners.reserve(1000);
    sessions.reserve(1000);
    for (uint32 i = 0; i < 1000; ++i) {
        auto draft = make_draft({1, 1, 1});
        REQUIRE(draft.fill(color_id{static_cast<uint8>(1 + i % 200)}));
        auto owner = store.create_dynamic(std::move(draft));
        REQUIRE(owner);
        owners.push_back(std::move(*owner));
        auto edit = owners.back().edit();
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
        REQUIRE(owners[i].handle().snapshot()->read().voxel_at({0, 0, 0}).color == color_id{201});
    }
    REQUIRE(::vw::content::model_diagnostics::inspect(store).published_models == 500);
    REQUIRE(::vw::content::model_diagnostics::inspect(store).active_sessions == 0);
    owners.clear();
    REQUIRE(::vw::content::model_diagnostics::inspect(store).live_roots == 0);
}

TEST_CASE(
    "retained model versions restore as new revisions without copying payload",
    "[model][store][model_document]"
) {
    vw::content::model_store store;
    auto owner     = make_owner(store);
    const auto ref = owner.handle();
    auto original  = ref.snapshot();
    REQUIRE(original);
    auto retained = original->retain();
    REQUIRE(retained);
    auto edit = owner.edit();
    REQUIRE(edit);
    REQUIRE(edit->set_voxel({0, 0, 0}, {color_id{11}, material_id{12}}));
    REQUIRE(edit->set_state({0, 0, 0}, voxel_state{13}));
    REQUIRE(edit->set_pivot({14.0F, 15.0F, 16.0F}));
    REQUIRE(edit->commit() == 2);
    auto changed = ref.snapshot();
    REQUIRE(changed);
    const auto copies = ::vw::content::model_diagnostics::inspect(store).copied_pages;
    const auto dense  = ::vw::content::model_diagnostics::inspect(store).unique_dense_pages;
    REQUIRE(owner.restore(*original) == 3);
    REQUIRE(owner.handle() == ref);
    REQUIRE(::vw::content::model_diagnostics::inspect(store).copied_pages == copies);
    REQUIRE(::vw::content::model_diagnostics::inspect(store).unique_dense_pages == dense);
    auto restored = ref.snapshot();
    REQUIRE(restored);
    REQUIRE(restored->read().voxel_at({0, 0, 0}) == voxel{color_id{3}, material_id{4}});
    REQUIRE(restored->read().state_at({0, 0, 0}) == voxel_state{7});
    REQUIRE(restored->read().pivot() == vec3f{2.5F, -3.0F, 4.0F});
    REQUIRE(original->read().revision() == 1);
    REQUIRE(changed->read().revision() == 2);
    REQUIRE(changed->read().state_at({0, 0, 0}) == voxel_state{13});
    REQUIRE(owner.restore(*changed) == 4);
    REQUIRE(ref.snapshot()->read().pivot() == vec3f{14.0F, 15.0F, 16.0F});
    owner.reset();
    REQUIRE_FALSE(ref.snapshot());
    auto independent = store.create_dynamic(*retained);
    REQUIRE(independent);
    auto change = independent->edit();
    REQUIRE(change);
    REQUIRE(change->set_state({0, 0, 0}, voxel_state{19}));
    REQUIRE(change->commit());
    REQUIRE(independent->handle() != ref);
    REQUIRE(independent->handle().snapshot()->read().state_at({0, 0, 0}) == voxel_state{19});
    REQUIRE(retained->read().state_at({0, 0, 0}) == voxel_state{7});
}

TEST_CASE(
    "model version restoration validates ownership writer shape and shutdown",
    "[model][store][model_document]"
) {
    vw::content::model_store foreign;
    auto foreign_owner   = make_owner(foreign);
    auto foreign_version = foreign_owner.handle().snapshot();
    REQUIRE(foreign_version);
    auto store   = std::make_unique<vw::content::model_store>();
    auto owner   = make_owner(*store);
    auto version = owner.handle().snapshot();
    REQUIRE(version);
    vw::content::model_snapshot empty;
    REQUIRE(empty.retain().error() == vw::content::model_error::invalid_handle);
    REQUIRE(store->create_dynamic(empty).error() == vw::content::model_error::invalid_handle);
    REQUIRE(
        store->create_dynamic(*foreign_version).error() == vw::content::model_error::wrong_store
    );
    REQUIRE(owner.restore(*foreign_version).error() == vw::content::model_error::wrong_store);
    auto edit = owner.edit();
    REQUIRE(edit);
    REQUIRE(owner.restore(*version).error() == vw::content::model_error::busy_writer);
    edit->abort();
    REQUIRE(owner.handle().snapshot()->read().revision() == 1);
    REQUIRE(version->read().state_at({0, 0, 0}) == voxel_state{7});
    store.reset();
    REQUIRE(version->retain().error() == vw::content::model_error::closing);

    REQUIRE(owner.restore(*version).error() == vw::content::model_error::closing);
    REQUIRE(version->read().revision() == 1);
}

static_assert(std::is_trivially_copyable_v<vw::content::model>);

TEST_CASE(
    "borrowed model handles expire on scope release and distinguish reused slots", "[model][store]"
) {
    using namespace vw::content;
    model_store store;
    model expired;
    CHECK_FALSE(expired.valid());
    REQUIRE(expired.snapshot().error() == model_error::invalid_handle);
    model_snapshot pinned;
    {
        auto scope = store.create_scope();
        REQUIRE(scope);
        auto draft = model_draft::create({8, 1, 1}, 2);
        REQUIRE(draft);
        REQUIRE(draft->fill(color_id{9}));
        auto published = store.publish_static(*scope, std::move(*draft));
        REQUIRE(published);
        REQUIRE_FALSE(draft->valid());
        REQUIRE(model_diagnostics::inspect(*published).has_value());
        expired      = *published;
        auto version = expired.snapshot();
        REQUIRE(version);
        pinned = std::move(*version);
    }
    REQUIRE_FALSE(expired.valid());
    CHECK(expired.read().error() == model_error::stale_handle);
    CHECK(model_diagnostics::inspect(expired).error() == model_error::stale_handle);
    auto replacement = model_draft::create({8, 1, 1}, 2);
    REQUIRE(replacement);
    auto owner = store.create_dynamic(std::move(*replacement));
    REQUIRE(owner);
    CHECK(owner->handle().id() != expired.id());
    CHECK(pinned.read().voxel_at({7, 0, 0}).color == color_id{9});
}

TEST_CASE(
    "replacement and undo publish shape and scale changes under one model identity",
    "[model][store]"
) {
    using namespace vw::content;
    model_store store;
    auto owner         = make_owner(store);
    const auto handle  = owner.handle();
    const auto initial = handle.snapshot();
    REQUIRE(initial);
    auto draft = model_draft::create({2, 1, 1}, 1);
    REQUIRE(draft);
    REQUIRE(draft->set_voxel({1, 0, 0}, color_id{11}));
    REQUIRE(owner.replace(std::move(*draft)) == 2);
    CHECK(owner.handle().id() == handle.id());
    REQUIRE(handle.read()->size() == vec3i{2, 1, 1});
    REQUIRE(handle.read()->voxel_at({1, 0, 0}).color == color_id{11});
    REQUIRE(owner.restore(*initial) == 3);
    CHECK(owner.handle().id() == handle.id());
    REQUIRE(handle.read()->size() == vec3i{9, 9, 9});
    REQUIRE(handle.read()->world_units_per_voxel() == 16);
    REQUIRE(handle.read()->state_at({0, 0, 0}) == voxel_state{7});
    CHECK(initial->read().revision() == 1);
}

TEST_CASE(
    "a failed model edit poisons the transaction and preserves every visible revision",
    "[model][store][transaction]"
) {
    using namespace vw::content;
    model_store store;
    auto first  = make_owner(store);
    auto second = make_owner(store);
    auto one    = first.edit();
    auto two    = second.edit();
    REQUIRE(one);
    REQUIRE(two);
    REQUIRE(one->fill(color_id{12}));
    REQUIRE(two->set_state({9, 0, 0}, voxel_state{2}).error() == model_error::invalid_position);
    REQUIRE(two->commit().error() == model_error::canceled);
    std::array edits{std::move(*one), std::move(*two)};
    REQUIRE(store.commit(edits).error() == model_error::canceled);
    CHECK(first.handle().read()->revision() == 1);
    CHECK(second.handle().read()->revision() == 1);
    CHECK(first.handle().read()->voxel_at({0, 0, 0}).color == color_id{3});
}