#include <catch2/catch_test_macros.hpp>

import std;

import vw.core;
import vw.world.content;
import vw.world;
import vw.gfx;

using namespace vw;

namespace {

class pool_fixture {
public:
    pool_fixture()
        : executor_{2}
        , pool_{registry_, executor_}
        , model_{std::make_shared<vw::content::model>(identity_pool_, pages_, 64, 64, 64)} {
        for (int32 x = 0; x < 64; ++x) {
            for (int32 z = 0; z < 64; ++z) {
                const int32 height = 8 + ((x + z) % 3);
                for (int32 y = 0; y < height; ++y) {
                    model_->set_voxel(x, y, z, color_ids::green[6]);
                }
            }
        }
    }

    [[nodiscard]] auto pool() -> gfx::mesh_pool& {
        return pool_;
    }

    [[nodiscard]] auto identity() const -> vw::content::model_identity {
        return model_->get_identity();
    }

    [[nodiscard]] auto voxels() -> vw::content::model& {
        return *model_;
    }

    auto request(
        int32 step
    ) -> void {
        REQUIRE(pool_.request_mesh(
            vw::content::legacy_model_resource(model_), nullptr, gfx::mesh_options{.lod_step = step}
        ));
    }

    auto settle() -> void {
        pool_.wait_for_generation();
        pool_.process_completed(64);
    }

private:
    vw::content::model_identity_pool identity_pool_;
    vw::content::page_pool pages_;
    voxel_catalog registry_;
    task_executor executor_;
    gfx::mesh_pool pool_;
    std::shared_ptr<vw::content::model> model_;
};

}  // namespace

TEST_CASE(
    "a closed mesh pool rejects requests without leaving a pending completion", "[mesh][jobs]"
) {
    vw::content::model_registry models;
    auto model = vw::content::create_model_resource(models, vec3i{8, 8, 8});
    model.edit().set(1, 1, 1, color_ids::gray[8]);
    voxel_catalog registry;
    task_executor jobs{1};
    gfx::mesh_pool pool{registry, jobs};

    pool.stop_gen_threads();
    REQUIRE_FALSE(pool.request_mesh(model, nullptr));
    REQUIRE_FALSE(pool.is_pending(model.identity()));
    REQUIRE(pool.get_pending_count() == 0);
    pool.process_completed(64);
    REQUIRE_FALSE(pool.has(model.identity()));
}

TEST_CASE(
    "closing one mesh pool leaves another pool on the same workers usable", "[mesh][jobs]"
) {
    vw::content::model_registry models;
    auto model = vw::content::create_model_resource(models, vec3i{8, 8, 8});
    model.edit().set(1, 1, 1, color_ids::gray[8]);
    voxel_catalog registry;
    task_executor jobs{1};
    gfx::mesh_pool first{registry, jobs};
    gfx::mesh_pool second{registry, jobs};

    first.stop_gen_threads();
    REQUIRE(second.request_mesh(model, nullptr));
    second.wait_for_generation();
    second.process_completed(64);
    REQUIRE(second.has(model.identity()));
    REQUIRE(jobs.get_stats().queued == 0);
    REQUIRE(jobs.get_stats().running == 0);
}

TEST_CASE(
    "a pending managed mesh survives removal of its owner and store", "[mesh][model_runtime]"
) {
    vw::content::model_identity_pool identities;
    voxel_catalog registry;
    std::promise<void> released;
    std::promise<void> started;
    auto gate  = released.get_future().share();
    auto begun = started.get_future();
    task_executor jobs{1};
    task_group blocker{jobs};
    gfx::mesh_pool pool{registry, jobs};
    using release_signal = decltype([](std::promise<void>* signal) { signal->set_value(); });
    std::unique_ptr<std::promise<void>, release_signal> unblock{&released};
    REQUIRE(jobs.submit(blocker, [gate, &started](uint32) {
        started.set_value();
        gate.wait();
    }));
    REQUIRE(begun.wait_for(std::chrono::seconds{5}) == std::future_status::ready);
    vw::content::model_identity asked;
    {
        vw::content::model_store store{identities};
        auto builder = store.create_builder({64, 64, 64});
        REQUIRE(builder.has_value());
        REQUIRE(builder->fill(color_ids::red[8]).has_value());
        auto owner = store.create_dynamic(std::move(*builder));
        REQUIRE(owner.has_value());
        auto resource = vw::content::resource_from(store, owner->reference());
        REQUIRE(resource.has_value());
        asked = resource->identity();
        REQUIRE(pool.request_mesh(*resource, nullptr));
        REQUIRE(pool.is_pending(asked));
        owner->reset();
        CHECK_FALSE(resource->valid());
    }
    unblock.reset();
    pool.wait_for_generation();
    pool.process_completed(64);
    CHECK_FALSE(pool.has(asked));
    CHECK(pool.get_pending_count() == 0);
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
    vw::content::model_registry registry;
    auto model = vw::content::create_model_resource(registry, vec3i{64, 64, 64});
    model.edit().set(63, 2, 2, color_ids::gray[8]);
    auto neighbor = vw::content::create_model_resource(registry, vec3i{64, 64, 64});
    neighbor.edit().set(0, 2, 2, color_ids::gray[8]);
    auto volume = std::make_shared<vw::content::chunk_volume>(model);
    for (const spatial::cube::face face : spatial::cube::faces) {
        volume->set_boundary_air(face);
    }

    voxel_catalog voxels;
    task_executor jobs{1};
    task_group blocker{jobs};
    gfx::mesh_pool pool{voxels, jobs};
    std::promise<void> released;
    std::promise<void> started;
    auto gate            = released.get_future().share();
    auto begun           = started.get_future();
    using release_signal = decltype([](std::promise<void>* signal) { signal->set_value(); });
    std::unique_ptr<std::promise<void>, release_signal> unblock{&released};
    REQUIRE(jobs.submit(blocker, [gate, &started](uint32) {
        started.set_value();
        gate.wait();
    }));
    REQUIRE(begun.wait_for(std::chrono::seconds{5}) == std::future_status::ready);
    const auto identity = model.identity();
    REQUIRE(pool.request_mesh(model, volume, gfx::mesh_options{.lod_step = 1}));
    REQUIRE(pool.request_mesh(model, volume, gfx::mesh_options{.lod_step = 2}));
    REQUIRE(pool.is_pending(identity, 1));
    REQUIRE(pool.is_pending(identity, 2));
    const auto before = volume->boundary_revision();
    volume->set_boundary_slice(spatial::cube::face::pos_x, neighbor.read());
    REQUIRE(volume->boundary_revision() > before);
    REQUIRE(model.identity() == identity);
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
    vw::content::model_registry registry;
    auto model = vw::content::create_model_resource(registry, vec3i{64, 64, 64});
    model.edit().set(63, 2, 2, color_ids::gray[8]);
    auto neighbor = vw::content::create_model_resource(registry, vec3i{64, 64, 64});
    neighbor.edit().set(0, 2, 2, color_ids::gray[8]);
    auto volume = std::make_shared<vw::content::chunk_volume>(model);
    volume->set_boundary_air(spatial::cube::face::pos_x);
    voxel_catalog voxels;
    task_executor jobs{2};
    gfx::mesh_pool pool{voxels, jobs};
    REQUIRE(pool.request_mesh(model, volume));
    pool.wait_for_generation();
    volume->set_boundary_slice(spatial::cube::face::pos_x, neighbor.read());
    const auto revision = volume->boundary_revision();
    volume->set_boundary_slice(spatial::cube::face::pos_x, neighbor.read());
    REQUIRE(volume->boundary_revision() == revision);
    const auto boundary = volume->share_boundary();
    pool.process_completed(64);
    REQUIRE_FALSE(pool.has(model.identity()));
    REQUIRE_FALSE(pool.is_pending(model.identity()));
    REQUIRE(volume->share_boundary() == boundary);
    REQUIRE(volume->boundary_revision() == revision);
    REQUIRE(pool.request_mesh(model, volume));
    pool.wait_for_generation();
    pool.process_completed(64);
    REQUIRE(pool.get(model.identity())->quads.size() == 5);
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
    fixture.voxels().set_voxel(0, 40, 0, color_ids::gray[8]);
    const auto after = fixture.identity();
    REQUIRE(before.generation != after.generation);

    fixture.request(1);
    fixture.settle();

    REQUIRE(fixture.pool().has(after, 1));
    REQUIRE_FALSE(fixture.pool().has(after, 2));
    REQUIRE(fixture.pool().get_gen_stats().held == 1);
}

TEST_CASE(
    "a mesh is built from the voxels the model had when it was asked for", "[mesh]"
) {
    pool_fixture untouched;
    untouched.request(1);
    untouched.settle();
    const auto expected = untouched.pool().get(untouched.identity(), 1);
    REQUIRE(expected);

    for (int32 round = 0; round < 20; ++round) {
        pool_fixture fixture;
        const auto asked = fixture.identity();
        fixture.request(1);
        for (int32 x = 0; x < 64; ++x) {
            for (int32 z = 0; z < 64; ++z) {
                fixture.voxels().set_voxel(x, 30, z, color_ids::gray[8]);
                fixture.voxels().set_voxel(x, 0, z, color_ids::air);
            }
        }
        fixture.settle();

        const auto built = fixture.pool().get(asked, 1);
        REQUIRE(built);
        REQUIRE(built->quads.size() == expected->quads.size());
        REQUIRE(built->face_counts == expected->face_counts);
    }
}

TEST_CASE(
    "how long the snapshot for a mesh task takes", "[.snapshot_measure]"
) {
    pool_fixture fixture;
    constexpr int32 rounds = 2000;

    const auto began = std::chrono::steady_clock::now();
    uint64 pages     = 0;
    for (int32 round = 0; round < rounds; ++round) {
        const auto copy = fixture.voxels().snapshot();
        pages += static_cast<uint64>(!copy->is_empty(0, 0, 0));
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
    vw::content::model_identity_pool identity_pool;
    vw::content::page_pool pages;
    voxel_catalog registry;
    task_executor jobs{2};
    gfx::mesh_pool pool{registry, jobs};

    auto small = std::make_shared<vw::content::model>(identity_pool, pages, 32, 32, 32);
    small->set_voxel(4, 4, 4, color_ids::gray[8]);

    REQUIRE(pool.request_mesh(
        vw::content::legacy_model_resource(small), nullptr, gfx::mesh_options{.lod_step = 4}
    ));
    pool.wait_for_generation();
    pool.process_completed(64);

    const auto id = small->get_identity();

    REQUIRE(pool.has(id, 4));
    REQUIRE_FALSE(pool.has(id, 1));

    const auto* built = pool.get(id, 4);
    REQUIRE(built != nullptr);
    REQUIRE(built->lod_step == 1);
    REQUIRE(gfx::mesh_key_of(id, built->lod_step).level == 0);
    REQUIRE(gfx::effective_lod_step(small->read_view(), 4) == 1);
}
