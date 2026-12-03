#include <catch2/catch_test_macros.hpp>

import std;

import vw.core;
import vw.world.content;
import vw.world;
import vw.gfx;

using namespace vw;

namespace {

auto placed_voxel(
    vw::content::model_store& store, vec3i size, vec3i at, color_id color
) -> vw::content::model_owner {
    auto draft = vw::content::model_draft::create(size);
    REQUIRE(draft);
    REQUIRE(draft->set_voxel(at, color));
    auto owner = store.create_dynamic(std::move(*draft));
    REQUIRE(owner);
    return std::move(*owner);
}

class pool_fixture {
public:
    pool_fixture() : executor_{2}, pool_{registry_, executor_} {
        auto draft = vw::content::model_draft::create({64, 64, 64});
        REQUIRE(draft);
        for (int32 x = 0; x < 64; ++x) {
            for (int32 z = 0; z < 64; ++z) {
                const int32 height = 8 + ((x + z) % 3);
                for (int32 y = 0; y < height; ++y)
                    REQUIRE(draft->set_voxel({x, y, z}, color_ids::green[6]));
            }
        }
        auto owner = store_.create_dynamic(std::move(*draft));
        REQUIRE(owner);
        owner_ = std::move(*owner);
    }
    [[nodiscard]] auto pool() -> gfx::mesh_pool& {
        return pool_;
    }
    [[nodiscard]] auto identity() const -> gfx::mesh_version {
        return gfx::mesh_version::of(owner_.handle());
    }
    [[nodiscard]] auto owner() -> vw::content::model_owner& {
        return owner_;
    }
    auto request(
        int32 step
    ) -> void {
        REQUIRE(pool_.request_mesh(owner_.handle(), nullptr, gfx::mesh_options{.lod_step = step}));
    }
    auto settle() -> void {
        pool_.wait_for_generation();
        pool_.process_completed(64);
    }

private:
    vw::content::model_store store_;
    vw::content::model_owner owner_;
    voxel_catalog registry_;
    task_executor executor_;
    gfx::mesh_pool pool_;
};
}  // namespace

TEST_CASE(
    "a closed mesh pool rejects requests without leaving a pending completion", "[mesh][jobs]"
) {
    vw::content::model_store store;
    auto owner       = placed_voxel(store, {8, 8, 8}, {1, 1, 1}, color_ids::gray[8]);
    const auto model = owner.handle();
    voxel_catalog registry;
    task_executor jobs{1};
    gfx::mesh_pool pool{registry, jobs};

    pool.stop_gen_threads();
    REQUIRE_FALSE(pool.request_mesh(model, nullptr));
    REQUIRE_FALSE(pool.is_pending(gfx::mesh_version::of(model)));
    REQUIRE(pool.get_pending_count() == 0);
    pool.process_completed(64);
    REQUIRE_FALSE(pool.has(gfx::mesh_version::of(model)));
}

TEST_CASE(
    "closing one mesh pool leaves another pool on the same workers usable", "[mesh][jobs]"
) {
    vw::content::model_store store;
    auto owner       = placed_voxel(store, {8, 8, 8}, {1, 1, 1}, color_ids::gray[8]);
    const auto model = owner.handle();
    voxel_catalog registry;
    task_executor jobs{1};
    gfx::mesh_pool first{registry, jobs};
    gfx::mesh_pool second{registry, jobs};

    first.stop_gen_threads();
    REQUIRE(second.request_mesh(model, nullptr));
    second.wait_for_generation();
    second.process_completed(64);
    REQUIRE(second.has(gfx::mesh_version::of(model)));
    REQUIRE(jobs.get_stats().queued == 0);
    REQUIRE(jobs.get_stats().running == 0);
}

TEST_CASE(
    "managed mesh versions stay pinned until workers finish", "[mesh][model_runtime]"
) {
    auto store = std::make_unique<vw::content::model_store>();
    voxel_catalog registry;
    std::promise<void> released;
    std::promise<void> started;
    auto gate  = released.get_future().share();
    auto begun = started.get_future();
    task_executor jobs{1};
    task_group<std::function<void()>> blocker{
        jobs, [](uint32, std::function<void()>& work) { work(); }
    };
    gfx::mesh_pool pool{registry, jobs};
    using release_signal = decltype([](std::promise<void>* signal) { signal->set_value(); });
    std::unique_ptr<std::promise<void>, release_signal> unblock{&released};
    REQUIRE(blocker.submit([gate, &started] {
        started.set_value();
        gate.wait();
    }));
    REQUIRE(begun.wait_for(std::chrono::seconds{5}) == std::future_status::ready);

    auto draft = vw::content::model_draft::create({64, 64, 64});
    REQUIRE(draft);
    REQUIRE(draft->fill(color_ids::red[8]));
    auto owner = store->create_dynamic(std::move(*draft));
    REQUIRE(owner);
    const auto model  = owner->handle();
    const auto before = gfx::mesh_version::of(model);
    REQUIRE(pool.request_mesh(model, nullptr));
    REQUIRE(pool.is_pending(before));
    REQUIRE(vw::content::model_diagnostics::inspect(*store).active_leases == 1);

    SECTION("a retired slot keeps its version until the detached task finishes") {
        owner->reset();
        REQUIRE_FALSE(model.valid());
        pool.remove(before);
        REQUIRE(pool.get_pending_count() == 0);
        pool.process_completed(0);
        REQUIRE(vw::content::model_diagnostics::inspect(*store).active_leases == 1);

        unblock.reset();
        pool.wait_for_generation();
        pool.process_completed(0);
        CHECK_FALSE(pool.has(before));
        CHECK(vw::content::model_diagnostics::inspect(*store).active_leases == 0);
    }

    SECTION("an asset store can disappear while the task is still queued") {
        owner->reset();
        store.reset();
        CHECK_FALSE(model.valid());

        unblock.reset();
        pool.wait_for_generation();
        pool.process_completed(64);
        CHECK_FALSE(pool.has(before));
        CHECK(pool.get_pending_count() == 0);
    }

    SECTION("only the latest request can publish after a slot is reused") {
        auto edit = owner->edit();
        REQUIRE(edit.has_value());
        REQUIRE(edit->fill(voxel{}).has_value());
        REQUIRE(edit->set_voxel({0, 0, 0}, color_ids::red[8]).has_value());
        REQUIRE(edit->commit().has_value());
        const auto after = gfx::mesh_version::of(model);
        REQUIRE(before != after);
        REQUIRE(vw::content::model_diagnostics::inspect(*store).live_roots == 2);
        REQUIRE(pool.request_mesh(model, nullptr));
        REQUIRE(vw::content::model_diagnostics::inspect(*store).active_leases == 2);

        unblock.reset();
        pool.wait_for_generation();
        pool.process_completed(64);
        CHECK_FALSE(pool.has(before));
        REQUIRE(pool.has(after));
        CHECK(pool.get(after)->quads.size() == 6);
        CHECK(vw::content::model_diagnostics::inspect(*store).active_leases == 0);
        CHECK(vw::content::model_diagnostics::inspect(*store).live_roots == 1);
    }

    SECTION("closing the pool retires queued versions") {
        unblock.reset();
        pool.stop_gen_threads();
        CHECK(pool.get_pending_count() == 0);
        CHECK(vw::content::model_diagnostics::inspect(*store).active_leases == 0);
    }
}

TEST_CASE(
    "the pool holds two levels of one model at once", "[mesh][lod]"
) {
    pool_fixture fixture;

    fixture.request(1);
    fixture.request(2);
    fixture.settle();

    const auto id = fixture.identity();

    REQUIRE(fixture.pool().has(id, 1));
    REQUIRE(fixture.pool().has(id, 2));

    const auto* fine   = fixture.pool().get(id, 1);
    const auto* coarse = fixture.pool().get(id, 2);

    REQUIRE(fine != nullptr);
    REQUIRE(coarse != nullptr);
    REQUIRE(fine->lod_step == 1);
    REQUIRE(coarse->lod_step == 2);
    REQUIRE(coarse->quads.size() < fine->quads.size());
    REQUIRE(fixture.pool().get_gen_stats().held == 2);
}

TEST_CASE(
    "boundary edits retire pending meshes across every level without editing content",
    "[mesh][boundary]"
) {
    vw::content::model_store store;
    auto owner          = placed_voxel(store, {64, 64, 64}, {63, 2, 2}, color_ids::gray[8]);
    auto other          = placed_voxel(store, {64, 64, 64}, {0, 2, 2}, color_ids::gray[8]);
    const auto model    = owner.handle();
    const auto neighbor = other.handle();
    auto volume         = std::make_shared<vw::content::chunk_volume>(model);
    for (const spatial::cube::face face : spatial::cube::faces) {
        volume->set_boundary_air(face);
    }

    voxel_catalog voxels;
    task_executor jobs{1};
    task_group<std::function<void()>> blocker{
        jobs, [](uint32, std::function<void()>& work) { work(); }
    };
    gfx::mesh_pool pool{voxels, jobs};
    std::promise<void> released;
    std::promise<void> started;
    auto gate            = released.get_future().share();
    auto begun           = started.get_future();
    using release_signal = decltype([](std::promise<void>* signal) { signal->set_value(); });
    std::unique_ptr<std::promise<void>, release_signal> unblock{&released};
    REQUIRE(blocker.submit([gate, &started] {
        started.set_value();
        gate.wait();
    }));
    REQUIRE(begun.wait_for(std::chrono::seconds{5}) == std::future_status::ready);
    const auto identity = gfx::mesh_version::of(model);
    REQUIRE(pool.request_mesh(model, volume, gfx::mesh_options{.lod_step = 1}));
    REQUIRE(pool.request_mesh(model, volume, gfx::mesh_options{.lod_step = 2}));
    REQUIRE(pool.is_pending(identity, 1));
    REQUIRE(pool.is_pending(identity, 2));
    const auto before = volume->boundary_revision();
    volume->set_boundary_slice(spatial::cube::face::pos_x, *neighbor.read());
    REQUIRE(volume->boundary_revision() > before);
    REQUIRE(gfx::mesh_version::of(model) == identity);
    pool.invalidate_boundary(identity, volume->boundary_revision());
    REQUIRE_FALSE(pool.is_pending(identity, 1));
    REQUIRE_FALSE(pool.is_pending(identity, 2));
    REQUIRE(pool.get_pending_count() == 0);
    REQUIRE(pool.request_mesh(model, volume));
    REQUIRE(pool.is_pending(identity));
    unblock.reset();
    pool.wait_for_generation();
    pool.process_completed(64);
    REQUIRE(pool.has(identity));
    REQUIRE_FALSE(pool.has(identity, 2));
    REQUIRE(pool.get(identity)->quads.size() == 5);
    const auto revision = volume->boundary_revision();
    REQUIRE(volume->share_boundary() == nullptr);
    volume->release_boundary();
    REQUIRE(volume->boundary_revision() == revision);
}

TEST_CASE(
    "stale boundary completions cannot publish a mesh or clear fresher neighbor data",
    "[mesh][boundary]"
) {
    vw::content::model_store store;
    auto owner          = placed_voxel(store, {64, 64, 64}, {63, 2, 2}, color_ids::gray[8]);
    auto other          = placed_voxel(store, {64, 64, 64}, {0, 2, 2}, color_ids::gray[8]);
    const auto model    = owner.handle();
    const auto neighbor = other.handle();
    auto volume         = std::make_shared<vw::content::chunk_volume>(model);
    volume->set_boundary_air(spatial::cube::face::pos_x);
    voxel_catalog voxels;
    task_executor jobs{2};
    gfx::mesh_pool pool{voxels, jobs};
    REQUIRE(pool.request_mesh(model, volume));
    pool.wait_for_generation();
    volume->set_boundary_slice(spatial::cube::face::pos_x, *neighbor.read());
    const auto revision = volume->boundary_revision();
    volume->set_boundary_slice(spatial::cube::face::pos_x, *neighbor.read());
    REQUIRE(volume->boundary_revision() == revision);
    const auto boundary = volume->share_boundary();
    pool.process_completed(64);
    REQUIRE_FALSE(pool.has(gfx::mesh_version::of(model)));
    REQUIRE_FALSE(pool.is_pending(gfx::mesh_version::of(model)));
    REQUIRE(volume->share_boundary() == boundary);
    REQUIRE(volume->boundary_revision() == revision);
    REQUIRE(pool.request_mesh(model, volume));
    pool.wait_for_generation();
    pool.process_completed(64);
    REQUIRE(pool.get(gfx::mesh_version::of(model))->quads.size() == 5);
    REQUIRE(volume->share_boundary() == nullptr);
    REQUIRE(volume->boundary_revision() == revision);
}

TEST_CASE(
    "evicting one level leaves the other standing", "[mesh][lod]"
) {
    pool_fixture fixture;

    fixture.request(1);
    fixture.request(2);
    fixture.settle();

    const auto id = fixture.identity();
    fixture.pool().evict(id, 2);

    REQUIRE(fixture.pool().has(id, 1));
    REQUIRE_FALSE(fixture.pool().has(id, 2));
    REQUIRE(fixture.pool().get_gen_stats().held == 1);
}

TEST_CASE(
    "editing the model retires every level it had", "[mesh][lod]"
) {
    pool_fixture fixture;

    fixture.request(1);
    fixture.request(2);
    fixture.settle();
    REQUIRE(fixture.pool().get_gen_stats().held == 2);

    const auto before = fixture.identity();
    auto edit         = fixture.owner().edit();
    REQUIRE(edit);
    REQUIRE(edit->set_voxel({0, 40, 0}, color_ids::gray[8]));
    REQUIRE(edit->commit());
    const auto after = fixture.identity();
    REQUIRE(before.revision != after.revision);

    fixture.request(1);
    fixture.settle();

    REQUIRE(fixture.pool().has(after, 1));
    REQUIRE_FALSE(fixture.pool().has(after, 2));
    REQUIRE(fixture.pool().get_gen_stats().held == 1);
}

TEST_CASE(
    "mesh completion drops a superseded revision even without a new request", "[mesh]"
) {
    pool_fixture fixture;
    const auto asked = fixture.identity();
    fixture.request(1);
    auto edit = fixture.owner().edit();
    REQUIRE(edit);
    REQUIRE(edit->fill(color_ids::air));
    REQUIRE(edit->commit());
    fixture.settle();
    REQUIRE_FALSE(fixture.pool().has(asked));
    REQUIRE_FALSE(fixture.pool().has(fixture.identity()));
    fixture.request(1);
    fixture.settle();
    REQUIRE(fixture.pool().get(fixture.identity())->quads.empty());
}
TEST_CASE(
    "how long the snapshot for a mesh task takes", "[.snapshot_measure]"
) {
    pool_fixture fixture;
    constexpr int32 rounds = 2000;

    const auto began = std::chrono::steady_clock::now();
    uint64 pages     = 0;
    for (int32 round = 0; round < rounds; ++round) {
        const auto copy = fixture.owner().handle().snapshot();
        pages += static_cast<uint64>(!copy->read().voxel_at({0, 0, 0}).color.is_empty());
    }
    const float64 each_us =
        std::chrono::duration<float64, std::micro>(std::chrono::steady_clock::now() - began)
            .count() /
        rounds;

    std::println(std::cerr, "snapshot of a 64-cube with ten solid layers: {:.2f} us", each_us);
    REQUIRE(pages == rounds);
}

TEST_CASE(
    "the pool keys by the level asked for, the mesh by the one it got", "[mesh][lod]"
) {
    vw::content::model_store store;
    voxel_catalog registry;
    task_executor jobs{2};
    gfx::mesh_pool pool{registry, jobs};
    auto small = placed_voxel(store, {32, 32, 32}, {4, 4, 4}, color_ids::gray[8]);
    REQUIRE(pool.request_mesh(small.handle(), nullptr, gfx::mesh_options{.lod_step = 4}));
    pool.wait_for_generation();
    pool.process_completed(64);

    const auto id = gfx::mesh_version::of(small.handle());

    REQUIRE(pool.has(id, 4));
    REQUIRE_FALSE(pool.has(id, 1));

    const auto* built = pool.get(id, 4);
    REQUIRE(built != nullptr);
    REQUIRE(built->lod_step == 1);
    REQUIRE(gfx::lod_level_of(built->lod_step) == 0);
    REQUIRE(gfx::effective_lod_step(small.handle().snapshot()->read(), 4) == 1);
}

TEST_CASE(
    "mesh versions from distinct stores coexist across growing and reused cache buckets",
    "[mesh][model][store]"
) {
    vw::content::model_store first;
    vw::content::model_store second;
    auto first_scope  = first.create_scope().value();
    auto second_scope = second.create_scope().value();
    voxel_catalog catalog;
    task_executor jobs{2};
    gfx::mesh_pool pool{catalog, jobs};
    std::vector<gfx::mesh_version> versions;

    for (int32 i = 0; i < 40; ++i) {
        auto draft = vw::content::model_draft::create({2, 2, 2}).value();
        draft.fill(color_ids::gray[8]).value();
        auto model = i % 2 == 0 ?
            first.publish_static(first_scope, std::move(draft)) :
            second.publish_static(second_scope, std::move(draft));
        REQUIRE(model);
        REQUIRE(pool.request_mesh(*model, nullptr));
        versions.push_back(gfx::mesh_version::of(*model));
    }
    pool.wait_for_generation();
    pool.process_completed(64);
    REQUIRE(pool.get_gen_stats().held == versions.size());
    first_scope = {};
    pool.process_completed(64);
    for (std::size_t i = 0; i < versions.size(); ++i)
        CHECK(pool.has(versions[i]) == (i % 2 != 0));
    CHECK(pool.get_gen_stats().held == versions.size() / 2);
}