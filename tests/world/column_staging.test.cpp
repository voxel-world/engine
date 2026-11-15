#include <catch2/catch_test_macros.hpp>

import std;

import vw.core;
import vw.runtime.jobs;
import vw.asset;
import vw.ecs;
import vw.world;

using namespace vw;
using namespace vw::ecs;

namespace {

constexpr int32 view_distance = 2;

auto shallow_params() -> perlin_terrain_generator::params {
    perlin_terrain_generator::params p{};
    p.world_bottom_y = -192;
    p.island         = false;
    hills_biome hills{};
    p.biomes = {hills};
    return p;
}

class settled_grid {
public:
    settled_grid(
        world& w, job_system& jobs
    )
        : world_{&w}, jobs_{&jobs} {
        install(shallow_params());

        viewer_ = w.create().with<transform_component>().with<world_view_component>().get_entity();
        w.edit<world_view_component>(viewer_).view_distance = view_distance;

        settle();
    }

    auto install(
        const perlin_terrain_generator::params& params
    ) -> void {
        auto& models = world_->resource<asset::model_registry>();
        auto& gs     = world_->system<world_grid_system>();

        gs.set_grid(std::make_unique<world_grid>(*world_, 8));
        gs.set_loader(
            std::make_unique<chunk_loader>(
                std::make_unique<perlin_terrain_generator>(
                    models.get_identity_pool(), models.get_page_pool(), params
                ),
                *jobs_
            )
        );
        first_seen_.clear();
    }

    auto settle() -> void {
        auto& gs = world_->system<world_grid_system>();

        int32 quiet = 0;

        for (int32 frame = 0; frame < max_frames && quiet < quiet_frames; ++frame) {
            world_->update(0.016F);
            observe_();

            const auto& stats  = gs.get_stats();
            const bool waiting = stats.pending_count > 0 || stats.ready_count > 0;
            quiet              = (waiting || placed_this_frame_ > 0) ? 0 : quiet + 1;

            if (waiting && placed_this_frame_ == 0) {
                std::this_thread::sleep_for(std::chrono::milliseconds(1));
            }
        }
    }

    [[nodiscard]] auto grid() const -> const world_grid& {
        return *world_->system<world_grid_system>().grid();
    }

    auto move_to(
        vec3i column
    ) -> void {
        world_->edit<transform_component>(viewer_).set_position(
            vec3f{
                static_cast<float32>(column.x * chunk::size * 8),
                0.0F,
                static_cast<float32>(column.z * chunk::size * 8)
            }
        );
        world_->registry().request_change<world_view_component>(viewer_);
        settle();
    }

    [[nodiscard]] auto reissued() const -> std::size_t {
        std::size_t count = 0;

        world_->system<world_grid_system>().grid()->for_each_chunk(
            [&](vec3i coord, const chunk& c) {
                const auto it = first_seen_.find(coord);
                if (it != first_seen_.end() && !(it->second == c.get_model().identity())) {
                    ++count;
                }
            }
        );

        return count;
    }

    [[nodiscard]] auto seen_count() const -> std::size_t {
        return first_seen_.size();
    }

private:
    static constexpr int32 max_frames   = 4000;
    static constexpr int32 quiet_frames = 120;

    auto observe_() -> void {
        placed_this_frame_ = 0;

        world_->system<world_grid_system>().grid()->for_each_chunk(
            [&](vec3i coord, const chunk& c) {
                if (first_seen_.try_emplace(coord, c.get_model().identity()).second) {
                    ++placed_this_frame_;
                }
            }
        );
    }

    world* world_;
    job_system* jobs_;
    entity viewer_;
    std::unordered_map<vec3i, asset::model_identity> first_seen_;
    int32 placed_this_frame_ = 0;
};

}  // namespace

TEST_CASE(
    "a placed chunk is never reissued", "[world][grid]"
) {
    job_system jobs;
    world w;
    const settled_grid settled{w, jobs};

    REQUIRE(settled.seen_count() > 0);

    REQUIRE(settled.reissued() == 0);
}

TEST_CASE(
    "terrain demotion keeps a private leased root through return and shutdown", "[world][grid]"
) {
    job_system jobs;
    world w;
    settled_grid streamed{w, jobs};
    auto& gs          = w.system<world_grid_system>();
    auto& models      = w.system<model_system>();
    auto& grid        = *gs.grid();
    const auto levels = grid.column_levels({0, 0});
    REQUIRE_FALSE(levels.empty());
    const vec3i coord{0, levels.back(), 0};
    const vec3i local{8, 30, 8};
    const vec3i position = grid.chunk_to_world_coord(coord) + local * grid.world_units_per_voxel();
    grid.set_voxel(position, voxels::gray[8]);
    grid.set_state(position, voxel_state{9});
    auto* placed = grid.get_chunk(coord);
    REQUIRE(placed != nullptr);
    const vec3i support          = coord * chunk::size + local;
    const vec3i occupied         = support + vec3i{0, 1, 0};
    const vec3i removed_support  = support + vec3i{1, 0, 0};
    const vec3i removed_occupied = removed_support + vec3i{0, 1, 0};
    grid.set_voxel(occupied * grid.world_units_per_voxel(), voxels::air);
    grid.set_voxel(removed_support * grid.world_units_per_voxel(), voxels::gray[8]);
    grid.set_voxel(removed_occupied * grid.world_units_per_voxel(), voxels::air);
    REQUIRE(grid.plant_cover(occupied, 3));
    REQUIRE(grid.plant_cover(occupied, 5));
    REQUIRE(grid.plant_cover(removed_occupied, 2));
    grid.clear_cell(removed_occupied);
    REQUIRE(grid.cover_at(occupied) == 5);
    REQUIRE(grid.cover_at(removed_occupied) == 0);
    REQUIRE(placed->get_volume()->cover_payload().empty());
    const entity previous_owner   = placed->get_entity();
    const auto previous_resource  = placed->get_model();
    const auto previous_bridge    = placed->get_volume();
    const auto leases             = models.store().metrics().active_leases;
    const auto nonterrain_handles = models.store().metrics().active_handles - grid.chunk_count();

    streamed.move_to({3, 0, 0});

    CHECK_FALSE(grid.has_column({0, 0}));
    CHECK_FALSE(w.registry().alive(previous_owner));
    CHECK_FALSE(previous_resource.valid());
    CHECK_FALSE(previous_bridge->read_voxels().valid());
    CHECK(models.store().metrics().active_leases > leases);
    CHECK(models.store().metrics().active_handles == nonterrain_handles + grid.chunk_count());

    streamed.move_to({0, 0, 0});

    const auto* returned = grid.find_chunk(coord);
    REQUIRE(returned != nullptr);
    CHECK(returned->get_volume().get() != previous_bridge.get());
    CHECK(returned->get_entity() != previous_owner);
    CHECK(returned->get_model().read().get_voxel(local) == voxels::gray[8]);
    CHECK(returned->get_model().read().get_state(local) == voxel_state{9});
    CHECK(grid.cover_at(occupied) == 5);
    CHECK(grid.cover_at(removed_occupied) == 0);
    CHECK(returned->get_volume()->cover_payload().empty());
    CHECK(grid.export_cover_payload(coord).form_at(local) == 5);
    CHECK(grid.export_cover_payload(coord).form_at(local + vec3i{1, 0, 0}) == 0);
    CHECK(models.store().metrics().active_handles == nonterrain_handles + grid.chunk_count());

    streamed.move_to({3, 0, 0});
    REQUIRE(models.store().metrics().active_leases > leases);
    gs.shutdown();
    CHECK(models.store().metrics().active_leases == 0);
    CHECK(models.store().metrics().active_handles == nonterrain_handles);
    CHECK(models.store().metrics().live_roots == 0);
}

TEST_CASE(
    "world teardown releases terrain leases held by demoted columns", "[world][grid]"
) {
    job_system jobs;
    {
        world w;
        settled_grid streamed{w, jobs};
        streamed.move_to({3, 0, 0});
        REQUIRE(w.system<model_system>().store().metrics().active_leases > 0);
    }
    SUCCEED();
}

TEST_CASE(
    "a new generator fills the view without the viewer moving", "[world][grid]"
) {
    job_system jobs;
    world w;
    settled_grid settled{w, jobs};
    REQUIRE(settled.seen_count() > 0);

    auto reseeded = shallow_params();
    reseeded.seed = 7;
    settled.install(reseeded);
    settled.settle();

    REQUIRE(settled.seen_count() > 0);
    REQUIRE(settled.grid().has_column({0, 0}));
}

TEST_CASE(
    "a placed chunk knows every neighbour it has", "[world][grid]"
) {
    job_system jobs;
    world w;
    const settled_grid settled{w, jobs};

    auto& grid = *w.system<world_grid_system>().grid();

    std::size_t checked = 0;
    std::size_t missing = 0;

    grid.for_each_chunk([&](vec3i coord, const chunk& c) {
        for (const spatial::cube::face face : spatial::cube::faces) {
            if (!grid.has_chunk(coord + spatial::cube::normal_offset(face))) {
                continue;
            }
            ++checked;
            if ((c.known_neighbors() & spatial::cube::face_mask(face)) == 0) {
                ++missing;
            }
        }
    });

    REQUIRE(checked > 0);
    REQUIRE(missing == 0);
}

TEST_CASE(
    "buried rock costs no entity", "[world][grid]"
) {
    job_system jobs;
    world w;
    const settled_grid settled{w, jobs};

    auto& grid = *w.system<world_grid_system>().grid();

    constexpr int32 s = chunk::size;

    const auto seam_is_solid = [&](const chunk& neighbor, spatial::cube::face toward) -> bool {
        const spatial::cube::face facing_back = spatial::cube::opposite(toward);
        const int32 seam                      = spatial::cube::boundary_coordinate(facing_back, s);

        for (int32 a = 0; a < s; ++a) {
            for (int32 b = 0; b < s; ++b) {
                const vec3i local =
                    spatial::cube::lift_off_face_plane(facing_back, vec2i{a, b}, seam);

                if (neighbor.get_voxel(local).is_empty()) {
                    return false;
                }
            }
        }
        return true;
    };

    std::size_t skipped  = 0;
    std::size_t verified = 0;

    grid.for_each_chunk([&](vec3i coord, const chunk& c) {
        if (c.is_drawn()) {
            return;
        }
        ++skipped;

        INFO("chunk " << coord.x << "," << coord.y << "," << coord.z);

        if (!c.is_solid()) {
            bool all_air = true;
            for (int32 x = 0; x < s && all_air; ++x) {
                for (int32 y = 0; y < s && all_air; ++y) {
                    for (int32 z = 0; z < s && all_air; ++z) {
                        all_air = c.is_empty(x, y, z);
                    }
                }
            }
            REQUIRE(all_air);
            return;
        }

        for (const spatial::cube::face face : spatial::cube::faces) {
            INFO("face " << static_cast<int32>(face));

            auto* neighbor = grid.get_chunk(coord + spatial::cube::normal_offset(face));
            if (neighbor == nullptr) {
                REQUIRE((c.known_neighbors() & spatial::cube::face_mask(face)) != 0);
                continue;
            }

            REQUIRE(seam_is_solid(*neighbor, face));
            ++verified;
        }
    });

    REQUIRE(skipped > 0);
    REQUIRE(verified > 0);
    REQUIRE(grid.drawn_chunk_count() == grid.chunk_count() - skipped);
}

TEST_CASE(
    "a chunk with no entity still holds its voxels", "[world][grid]"
) {
    job_system jobs;
    world w;
    const settled_grid settled{w, jobs};

    auto& grid = *w.system<world_grid_system>().grid();

    std::size_t checked = 0;

    grid.for_each_chunk([&](vec3i coord, const chunk& c) {
        if (c.is_drawn() || !c.is_solid()) {
            return;
        }
        ++checked;

        INFO("chunk " << coord.x << "," << coord.y << "," << coord.z);
        REQUIRE_FALSE(c.is_empty(0, 0, 0));
        REQUIRE_FALSE(c.is_empty(chunk::size - 1, chunk::size - 1, chunk::size - 1));
    });

    REQUIRE(checked > 0);
}

TEST_CASE(
    "digging a seam tells both sides", "[world][grid]"
) {
    job_system jobs;
    world w;
    const settled_grid settled{w, jobs};

    auto& grid = *w.system<world_grid_system>().grid();

    std::optional<vec3i> target;
    grid.for_each_chunk([&](vec3i coord, const chunk& c) {
        if (target || c.is_drawn() || !c.is_solid()) {
            return;
        }
        if (grid.has_chunk(coord + vec3i{1, 0, 0})) {
            target = coord;
        }
    });

    REQUIRE(target.has_value());

    auto* digger = grid.get_chunk(*target);
    auto* east   = grid.get_chunk(*target + vec3i{1, 0, 0});
    REQUIRE(east != nullptr);
    REQUIRE_FALSE(digger->is_drawn());

    constexpr int32 last = chunk::size - 1;
    const vec3i local{last, 20, 30};
    const auto scale     = grid.world_units_per_voxel();
    const auto world_pos = grid.chunk_to_world_coord(*target) + (local * scale);

    grid.set_voxel(world_pos, voxels::air);

    REQUIRE(grid.get_voxel(world_pos).is_empty());

    REQUIRE(digger->is_drawn());
    REQUIRE(digger->known_neighbors() != 0);
    REQUIRE(east->is_drawn());
    REQUIRE(east->get_volume()->has_boundary_slice(spatial::cube::face::neg_x));
    REQUIRE_FALSE(
        east->get_volume()->is_boundary_solid(spatial::cube::face::neg_x, 0, local.y, local.z)
    );

    REQUIRE(
        east->get_volume()->is_boundary_solid(spatial::cube::face::neg_x, 0, local.y + 1, local.z)
    );
}

TEST_CASE(
    "the apron is generated but not placed", "[world][grid]"
) {
    job_system jobs;
    world w;
    const settled_grid settled{w, jobs};

    const auto& grid = settled.grid();

    const auto& stats = w.system<world_grid_system>().get_stats();
    INFO(
        "columns "
        << grid.column_count() << ", chunks " << grid.chunk_count() << ", staged "
        << stats.staged_count << ", active " << stats.active_count << ", pending "
        << stats.pending_count
    );

    for (int32 x = -view_distance; x <= view_distance; ++x) {
        for (int32 z = -view_distance; z <= view_distance; ++z) {
            INFO("column " << x << "," << z);
            REQUIRE(grid.has_column(vec2i{x, z}));
        }
    }

    std::size_t apron_placed = 0;
    for (int32 x = -view_distance - 1; x <= view_distance + 1; ++x) {
        for (int32 z = -view_distance - 1; z <= view_distance + 1; ++z) {
            const bool on_ring =
                std::abs(x) == view_distance + 1 || std::abs(z) == view_distance + 1;
            if (on_ring && grid.has_column(vec2i{x, z})) {
                ++apron_placed;
            }
        }
    }

    REQUIRE(apron_placed == 0);
}

TEST_CASE(
    "a level change hands the chunk its neighbour slices back", "[world][grid][lod]"
) {
    job_system jobs;
    world w;

    settled_grid streamed{w, jobs};

    auto& grid = *w.system<world_grid_system>().grid();
    auto& lod  = w.system<lod_system>();

    vec3i picked{};
    entity owner;

    grid.for_each_chunk([&](vec3i coord, const chunk& c) {
        if (owner.is_valid() || !c.get_entity().is_valid()) {
            return;
        }
        const bool under_viewer = coord.x == 0 && coord.z == 0;
        if (under_viewer) {
            return;
        }
        bool surrounded = true;
        for (const spatial::cube::face face : spatial::cube::faces) {
            surrounded = surrounded && grid.has_chunk(coord + spatial::cube::normal_offset(face));
        }
        if (surrounded) {
            picked = coord;
            owner  = c.get_entity();
        }
    });

    REQUIRE(owner.is_valid());

    auto& volume = *grid.get_chunk(picked)->get_volume();

    volume.release_boundary();
    for (const spatial::cube::face face : spatial::cube::faces) {
        REQUIRE_FALSE(volume.has_boundary_slice(face));
    }

    lod.set_default_base_distance(1.0F);
    w.step();

    REQUIRE(w.get<lod_level_component>(owner).level > 0);

    std::size_t back = 0;
    for (const spatial::cube::face face : spatial::cube::faces) {
        back += volume.has_boundary_slice(face) ? 1U : 0U;
    }

    REQUIRE(back == spatial::cube::faces.size());
}

TEST_CASE(
    "open sky reaches the mesher as an air slice", "[world][grid]"
) {
    job_system jobs;
    world w;

    settled_grid streamed{w, jobs};

    auto& grid = *w.system<world_grid_system>().grid();

    std::size_t tops    = 0;
    std::size_t sky_set = 0;

    grid.for_each_chunk([&](vec3i coord, const chunk& c) {
        const auto levels = grid.column_levels(vec2i{coord.x, coord.z});
        if (levels.empty() || coord.y != levels.back()) {
            return;
        }

        ++tops;

        const auto& vol = *c.get_volume();
        if (vol.has_boundary_slice(spatial::cube::face::pos_y)) {
            ++sky_set;
            for (int32 a = 0; a < 64; ++a) {
                REQUIRE_FALSE(vol.is_boundary_solid(spatial::cube::face::pos_y, a, 0, a));
            }
        }
    });

    REQUIRE(tops > 0);
    REQUIRE(sky_set == tops);
}

TEST_CASE(
    "a settled world leaves no sideways hole in any chunk", "[world][grid]"
) {
    job_system jobs;
    world w;

    settled_grid streamed{w, jobs};

    auto& grid = *w.system<world_grid_system>().grid();

    std::size_t checked = 0;
    std::size_t holes   = 0;
    std::string detail;

    grid.for_each_chunk([&](vec3i coord, const chunk& c) {
        if (!c.is_drawn()) {
            return;
        }
        for (const spatial::cube::face face : spatial::cube::faces) {
            if (spatial::cube::normal_axis(face) == spatial::cube::axis::y) {
                continue;
            }
            const auto at = coord + spatial::cube::normal_offset(face);
            if (!grid.has_chunk(at)) {
                continue;
            }
            ++checked;
            if (!c.get_volume()->has_boundary_slice(face)) {
                ++holes;
                const auto self_levels = grid.column_levels(vec2i{coord.x, coord.z});
                const auto near_levels = grid.column_levels(vec2i{at.x, at.z});
                detail += std::format(
                    "[{},{},{} face {} self {}..{} neighbour {}..{}] ",
                    coord.x,
                    coord.y,
                    coord.z,
                    static_cast<int32>(face),
                    self_levels.empty() ? 0 : self_levels.front(),
                    self_levels.empty() ? 0 : self_levels.back(),
                    near_levels.empty() ? 0 : near_levels.front(),
                    near_levels.empty() ? 0 : near_levels.back()
                );
            }
        }
    });

    INFO(detail);
    REQUIRE(checked > 0);
    REQUIRE(holes == 0);
}

TEST_CASE(
    "digging an edge of a chunk wakes the two chunks across its faces, not the diagonal one",
    "[world][grid]"
) {
    job_system jobs;
    world w;
    const settled_grid settled{w, jobs};

    auto& grid = *w.system<world_grid_system>().grid();
    auto& reg  = w.registry();

    const auto drawn = [&](vec3i coord) -> bool {
        const auto* c = grid.get_chunk(coord);
        return c != nullptr && c->is_drawn();
    };

    constexpr vec3i east{1, 0, 0};
    constexpr vec3i south{0, 0, 1};

    std::optional<vec3i> target;
    grid.for_each_chunk([&](vec3i coord, const chunk&) {
        if (!target && drawn(coord) && drawn(coord + east) && drawn(coord + south) &&
            drawn(coord + east + south)) {
            target = coord;
        }
    });
    REQUIRE(target.has_value());

    const auto woken = [&](vec3i coord) -> bool {
        const entity owner = grid.get_chunk(coord)->get_entity();
        return std::ranges::contains(reg.requested<model_component>(), owner);
    };

    REQUIRE_FALSE(woken(*target));

    constexpr int32 last = chunk::size - 1;
    const vec3i local{last, 20, last};
    grid.set_voxel(
        grid.chunk_to_world_coord(*target) + (local * grid.world_units_per_voxel()), voxels::air
    );

    REQUIRE(woken(*target));
    REQUIRE(woken(*target + east));
    REQUIRE(woken(*target + south));
    REQUIRE_FALSE(woken(*target + east + south));
}

namespace {

class stalling_generator final : public terrain_generator {
public:
    stalling_generator(
        std::unique_ptr<terrain_generator> inner, vec2i stalled, const std::atomic<bool>& released
    )
        : inner_{std::move(inner)}, stalled_{stalled}, released_{&released} {}

    auto generate(
        terrain_context& ctx
    ) -> void override {
        while (vec2i{ctx.cx, ctx.cz} == stalled_ && !released_->load()) {
            std::this_thread::sleep_for(std::chrono::milliseconds(1));
        }
        inner_->generate(ctx);
    }

private:
    std::unique_ptr<terrain_generator> inner_;
    vec2i stalled_;
    const std::atomic<bool>* released_;
};

struct release_on_exit {
    std::atomic<bool>* released;

    ~release_on_exit() {
        released->store(true);
    }
};

}  // namespace

TEST_CASE(
    "a column is placed once its four side neighbours are in, whatever the diagonal one does",
    "[world][grid]"
) {
    std::atomic<bool> released{false};

    job_system jobs{4};
    world w;

    auto& models = w.resource<asset::model_registry>();
    auto& gs     = w.system<world_grid_system>();

    gs.set_grid(std::make_unique<world_grid>(w, 8));
    gs.set_loader(
        std::make_unique<chunk_loader>(
            std::make_unique<stalling_generator>(
                std::make_unique<perlin_terrain_generator>(
                    models.get_identity_pool(), models.get_page_pool(), shallow_params()
                ),
                vec2i{view_distance + 1, view_distance + 1},
                released
            ),
            jobs
        )
    );

    const release_on_exit guard{&released};

    const entity viewer =
        w.create().with<transform_component>().with<world_view_component>().get_entity();
    w.edit<world_view_component>(viewer).view_distance = view_distance;

    const vec2i corner{view_distance, view_distance};
    for (int32 frame = 0; frame < 4000 && !gs.grid()->has_column(corner); ++frame) {
        w.step();
        std::this_thread::sleep_for(std::chrono::milliseconds(1));
    }

    REQUIRE(gs.grid()->has_column(corner));
    REQUIRE_FALSE(gs.grid()->has_column(corner + vec2i{1, 1}));
}

// см. docs/architecture/world.md#мировая-сетка
TEST_CASE(
    "an edit beside a column placed over several frames reaches its seam", "[world][grid]"
) {
    std::atomic<bool> released{false};

    job_system jobs{4};
    world w;

    auto& models = w.resource<asset::model_registry>();
    auto& gs     = w.system<world_grid_system>();

    const vec2i late{2, 0};
    const vec2i beside{1, 0};

    gs.set_grid(std::make_unique<world_grid>(w, 8));
    gs.set_loader(
        std::make_unique<chunk_loader>(
            std::make_unique<stalling_generator>(
                std::make_unique<perlin_terrain_generator>(
                    models.get_identity_pool(), models.get_page_pool(), shallow_params()
                ),
                late,
                released
            ),
            jobs
        )
    );

    const release_on_exit guard{&released};

    const entity viewer =
        w.create().with<transform_component>().with<world_view_component>().get_entity();
    w.edit<world_view_component>(viewer).view_distance = view_distance;

    const auto settled_apart = [&] {
        return gs.grid()->has_column({0, 0}) && gs.grid()->has_column({1, 1}) &&
            gs.grid()->has_column({1, -1});
    };
    for (int32 frame = 0; frame < 4000 && !settled_apart(); ++frame) {
        w.step();
        std::this_thread::sleep_for(std::chrono::milliseconds(1));
    }
    REQUIRE(settled_apart());
    REQUIRE_FALSE(gs.grid()->has_column(beside));

    released.store(true);
    auto& budget    = w.resource<frame_budget>();
    const auto step = [&] {
        budget.start(0.0F);
        w.step();
    };
    for (int32 frame = 0; frame < 4000 && !gs.grid()->has_column(beside); ++frame) {
        step();
        std::this_thread::sleep_for(std::chrono::milliseconds(1));
    }
    REQUIRE(gs.grid()->has_column(beside));
    REQUIRE_FALSE(gs.grid()->has_column(late));

    auto& grid       = *gs.grid();
    const int32 seam = ((beside.x + 1) * chunk::size) - 1;
    for (int32 frame = 0; frame < 400; ++frame) {
        step();
        if (grid.has_column(late)) {
            break;
        }
        const matter wall = frame % 2 == 0 ? matter{} : matter{voxels::gray[8]};
        static_cast<void>(grid.fill_voxels({seam, -190, 10}, {seam, 190, 20}, wall));
    }
    REQUIRE(grid.has_column(late));

    for (const int32 level : grid.column_levels(late)) {
        const vec3i coord{late.x, level, late.y};
        const auto& volume = *grid.find_chunk(coord)->get_volume();
        REQUIRE(volume.has_boundary_slice(spatial::cube::face::neg_x));
        const auto kept = volume.get_boundary_face(spatial::cube::face::neg_x).rows;
        grid.refresh_chunk(coord);
        INFO("level " << level);
        CHECK(kept == volume.get_boundary_face(spatial::cube::face::neg_x).rows);
    }
}

TEST_CASE(
    "columns are placed from the viewer outwards", "[world][grid]"
) {
    constexpr int32 wide_view = 5;

    job_system jobs;
    world w;

    auto& models = w.resource<asset::model_registry>();
    auto& gs     = w.system<world_grid_system>();
    gs.set_grid(std::make_unique<world_grid>(w, 8));
    gs.set_loader(
        std::make_unique<chunk_loader>(
            std::make_unique<perlin_terrain_generator>(
                models.get_identity_pool(), models.get_page_pool(), shallow_params()
            ),
            jobs
        )
    );

    const entity viewer =
        w.create().with<transform_component>().with<world_view_component>().get_entity();
    w.edit<world_view_component>(viewer).view_distance = wide_view;

    std::unordered_map<vec2i, int32> placed_at;
    uint32 backlog = 0;
    int32 quiet    = 0;
    for (int32 frame = 0; frame < 4000 && quiet < 120; ++frame) {
        w.step();

        bool placed = false;
        gs.grid()->for_each_chunk([&](vec3i coord, const chunk&) {
            placed = placed_at.try_emplace(vec2i{coord.x, coord.z}, frame).second || placed;
        });

        const auto& stats  = gs.get_stats();
        const bool waiting = stats.pending_count > 0 || stats.ready_count > 0;
        quiet              = (waiting || placed) ? 0 : quiet + 1;
        backlog            = std::max(backlog, stats.ready_count);
        if (waiting) {
            std::this_thread::sleep_for(std::chrono::milliseconds(2));
        }
    }

    INFO("deepest backlog of ready columns " << backlog);
    if (backlog <= 20) {
        SKIP("the workers were too slow to queue columns up, so nothing chose their order");
    }

    std::vector<std::pair<int32, int32>> order;
    for (const auto& [column, frame] : placed_at) {
        order.emplace_back(frame, (column.x * column.x) + (column.y * column.y));
    }
    REQUIRE(order.size() > 60);
    std::ranges::sort(order);

    const auto half = static_cast<std::ptrdiff_t>(order.size() / 2);
    const auto mean = [](auto first, auto last) -> float64 {
        float64 sum = 0.0;
        for (auto it = first; it != last; ++it) {
            sum += it->second;
        }
        return sum / static_cast<float64>(last - first);
    };

    const float64 early = mean(order.begin(), order.begin() + half);
    const float64 late  = mean(order.begin() + half, order.end());

    INFO("mean squared distance, first half " << early << ", second half " << late);
    REQUIRE(early * 1.5 < late);
}

TEST_CASE(
    "late upper terrain consumes buried world cover without replaying source payload",
    "[world][grid]"
) {
    world w;
    world_grid grid{w};
    auto lower = w.resource<asset::model_registry>().create_unnamed(64, 64, 64);
    lower->set_voxel(2, 63, 3, voxels::gray[8]);
    asset::cover_layer payload;
    REQUIRE(payload.set({2, 63, 3}, 3));
    auto source = std::make_shared<asset::chunk_volume>(lower, payload);
    REQUIRE(grid.place_chunk({0, 0, 0}, source) != nullptr);
    REQUIRE(grid.read_cover({0, 0, 0}).empty());
    grid.register_column({0, 0}, {0});
    REQUIRE(grid.cover_at({2, 64, 3}) == 3);
    REQUIRE(grid.plant_cover({2, 64, 3}, 5));
    REQUIRE(grid.place_chunk({0, 0, 0}, source) != nullptr);
    REQUIRE(grid.cover_at({2, 64, 3}) == 5);
    auto upper = w.resource<asset::model_registry>().create_unnamed(64, 64, 64);
    upper->set_voxel(2, 0, 3, voxels::gray[8]);
    REQUIRE(grid.place_chunk({0, 1, 0}, std::make_shared<asset::chunk_volume>(upper)) != nullptr);
    CHECK(grid.cover_at({2, 64, 3}) == 0);
    REQUIRE(grid.cover_import_reports().size() == 1);
    CHECK(grid.cover_import_reports().front().reason == cover_import_reason::terrain);
    CHECK(grid.cover_import_reports().front().source_chunk == vec3i{0, 0, 0});
    grid.register_column({0, 0}, {0, 1});
    grid.set_voxel(vec3i{2, 64, 3} * grid.world_units_per_voxel(), voxels::air);
    grid.register_column({0, 0}, {0, 1});
    CHECK(grid.cover_at({2, 64, 3}) == 0);
    CHECK(source->cover_payload().form_at({2, 63, 3}) == 3);
    grid.for_each_chunk([&](vec3i, const chunk& held) {
        CHECK(held.get_volume()->cover_payload().empty());
    });
}

TEST_CASE(
    "unloading an unregistered cover payload prevents a later import", "[world][grid]"
) {
    world w;
    world_grid grid{w};
    auto model = w.resource<asset::model_registry>().create_unnamed(64, 64, 64);
    model->set_voxel(2, 1, 3, voxels::gray[8]);
    asset::cover_layer payload;
    REQUIRE(payload.set({2, 1, 3}, 3));
    auto source = std::make_shared<asset::chunk_volume>(model, payload);
    REQUIRE(grid.place_chunk({0, 0, 0}, source) != nullptr);
    grid.unload_column({0, 0});
    grid.register_column({0, 0}, {0});
    CHECK(grid.cover_at({2, 2, 3}) == 0);
    CHECK(source->cover_payload().form_at({2, 1, 3}) == 3);
}
