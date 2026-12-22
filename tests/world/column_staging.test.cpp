#include <catch2/catch_test_macros.hpp>

import std;

import vw.core;
import vw.world.content;
import vw.world;
import vw.testing;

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
        world& w, task_executor& jobs
    )
        : world_{&w}, executor_{&jobs} {
        install(shallow_params());

        viewer_ = w.create().with<transform_component>().with<world_view_component>().get_entity();
        w.edit<world_view_component>(viewer_).view_distance = view_distance;

        settle();
    }

    auto install(
        const perlin_terrain_generator::params& params
    ) -> void {
        auto& gs = world_->system<world_grid_system>();

        gs.set_grid(std::make_unique<world_grid>(*world_, 8));
        gs.set_loader(
            std::make_unique<chunk_loader>(
                std::make_unique<perlin_terrain_generator>(params), *executor_
            )
        );
        first_seen_.clear();
    }

    auto settle() -> void {
        auto& gs = world_->system<world_grid_system>();

        int32 quiet = 0;

        for (int32 frame = 0; frame < max_frames && quiet < quiet_frames_(); ++frame) {
            world_->update(0.016F);
            observe_();

            const auto& stats  = gs.get_stats();
            const bool waiting = stats.pending_count > 0 || stats.ready_count > 0;
            quiet              = (waiting || placed_this_frame_ > 0) ? 0 : quiet + 1;

            if (waiting && placed_this_frame_ == 0) {
                gs.loader()->wait_idle();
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
                if (it != first_seen_.end() && !(it->second == c.get_model().id())) {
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
    static constexpr int32 max_frames = 4000;

    [[nodiscard]] auto quiet_frames_() const -> int32 {
        return (std::max(most_levels_, 1) * 2) + 2;
    }

    auto observe_() -> void {
        placed_this_frame_ = 0;

        const auto& grid = *world_->system<world_grid_system>().grid();
        grid.for_each_chunk([&](vec3i coord, const chunk& c) {
            if (first_seen_.try_emplace(coord, c.get_model().id()).second) {
                ++placed_this_frame_;
                most_levels_ = std::max(
                    most_levels_,
                    static_cast<int32>(grid.column_levels(vec2i{coord.x, coord.z}).size())
                );
            }
        });
    }

    world* world_;
    task_executor* executor_;
    entity viewer_;
    std::unordered_map<vec3i, vw::content::model_id> first_seen_;
    int32 placed_this_frame_ = 0;
    int32 most_levels_       = 0;
};

}  // namespace

namespace {

using vw::content::light_field;

auto settle_sky(
    world& w
) -> void {
    auto& gs = w.system<world_grid_system>();
    w.update(0.016F);
    for (int32 frame = 0; frame < 2000 && !gs.light_settled(); ++frame) {
        w.update(0.016F);
        std::this_thread::sleep_for(std::chrono::milliseconds{1});
    }
}

auto light_at(
    world_grid& grid, vw::content::light_channel channel, vec3i cell
) -> int32 {
    const vec3i chunk{cell.x >> 6, cell.y >> 6, cell.z >> 6};
    const auto* held = grid.get_chunk(chunk);
    if (held == nullptr || held->get_volume()->light(channel) == nullptr) {
        return -1;
    }
    return held->get_volume()->light(channel)->level_at(cell.x & 63, cell.y & 63, cell.z & 63);
}

auto sky_at(
    world_grid& grid, vec3i cell
) -> int32 {
    return light_at(grid, vw::content::light_channel::sky, cell);
}

}  // namespace

TEST_CASE(
    "a placed chunk is never reissued", "[world][grid]"
) {
    task_executor jobs;
    world w;
    const settled_grid settled{w, jobs};

    REQUIRE(settled.seen_count() > 0);

    REQUIRE(settled.reissued() == 0);
}

TEST_CASE(
    "terrain demotion keeps a private leased root through return and shutdown", "[world][grid]"
) {
    task_executor jobs;
    world w;
    const auto baseline_handles =
        ::vw::content::model_diagnostics::inspect(w.system<model_system>().store()).active_handles;
    settled_grid streamed{w, jobs};
    auto& gs          = w.system<world_grid_system>();
    auto& models      = w.system<model_system>();
    auto& grid        = *gs.grid();
    const auto levels = grid.column_levels({0, 0});
    REQUIRE_FALSE(levels.empty());
    const vec3i coord{0, levels.back(), 0};
    const vec3i local{8, 30, 8};
    const vec3i position = grid.chunk_to_world_coord(coord) + local * grid.world_units_per_voxel();
    grid.set_voxel(position, color_ids::gray[8]);
    grid.set_state(position, voxel_state{9});
    auto* placed = grid.get_chunk(coord);
    REQUIRE(placed != nullptr);
    const vec3i support          = coord * chunk::size + local;
    const vec3i occupied         = support + vec3i{0, 1, 0};
    const vec3i removed_support  = support + vec3i{1, 0, 0};
    const vec3i removed_occupied = removed_support + vec3i{0, 1, 0};
    grid.set_voxel(occupied * grid.world_units_per_voxel(), color_ids::air);
    grid.set_voxel(removed_support * grid.world_units_per_voxel(), color_ids::gray[8]);
    grid.set_voxel(removed_occupied * grid.world_units_per_voxel(), color_ids::air);
    REQUIRE(grid.plant_cover(occupied, 3));
    REQUIRE(grid.plant_cover(occupied, 5));
    REQUIRE(grid.plant_cover(removed_occupied, 2));
    grid.clear_cell(removed_occupied);
    REQUIRE(grid.cover_at(occupied) == 5);
    REQUIRE(grid.cover_at(removed_occupied) == 0);
    REQUIRE(placed->get_volume()->cover_payload().empty());
    const entity previous_owner  = placed->get_entity();
    const auto previous_resource = placed->get_model();
    const auto previous_bridge   = placed->get_volume();
    settle_sky(w);
    const auto leases = ::vw::content::model_diagnostics::inspect(models.store()).active_leases;

    streamed.move_to({3, 0, 0});

    CHECK_FALSE(grid.has_column({0, 0}));
    CHECK_FALSE(w.registry().alive(previous_owner));
    CHECK_FALSE(previous_resource.valid());
    CHECK_FALSE(previous_bridge->read_voxels().valid());
    CHECK(::vw::content::model_diagnostics::inspect(models.store()).active_leases > leases);
    CHECK(
        ::vw::content::model_diagnostics::inspect(models.store()).active_handles >=
        grid.chunk_count()
    );

    streamed.move_to({0, 0, 0});

    const auto* returned = grid.find_chunk(coord);
    REQUIRE(returned != nullptr);
    CHECK(returned->get_volume().get() != previous_bridge.get());
    CHECK(returned->get_entity() != previous_owner);
    CHECK(returned->get_model().read()->voxel_at(local).color == color_ids::gray[8]);
    CHECK(returned->get_model().read()->state_at(local) == voxel_state{9});
    CHECK(grid.cover_at(occupied) == 5);
    CHECK(grid.cover_at(removed_occupied) == 0);
    CHECK(returned->get_volume()->cover_payload().empty());
    CHECK(grid.export_cover_payload(coord).form_at(local) == 5);
    CHECK(grid.export_cover_payload(coord).form_at(local + vec3i{1, 0, 0}) == 0);
    CHECK(
        ::vw::content::model_diagnostics::inspect(models.store()).active_handles >=
        grid.chunk_count()
    );

    streamed.move_to({3, 0, 0});
    REQUIRE(::vw::content::model_diagnostics::inspect(models.store()).active_leases > leases);
    gs.shutdown();
    CHECK(::vw::content::model_diagnostics::inspect(models.store()).active_leases == 0);
    CHECK(
        ::vw::content::model_diagnostics::inspect(models.store()).active_handles == baseline_handles
    );
    CHECK(::vw::content::model_diagnostics::inspect(models.store()).live_roots == 0);
}

TEST_CASE(
    "world teardown releases terrain leases held by demoted columns", "[world][grid]"
) {
    task_executor jobs;
    {
        world w;
        settled_grid streamed{w, jobs};
        streamed.move_to({3, 0, 0});
        REQUIRE(
            ::vw::content::model_diagnostics::inspect(w.system<model_system>().store())
                .active_leases > 0
        );
    }
    SUCCEED();
}

TEST_CASE(
    "a new generator fills the view without the viewer moving", "[world][grid]"
) {
    task_executor jobs;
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
    task_executor jobs;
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
    task_executor jobs;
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

                if (neighbor.get_color(local).is_empty()) {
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
    task_executor jobs;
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
    task_executor jobs;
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

    grid.set_voxel(world_pos, color_ids::air);

    REQUIRE(grid.get_color(world_pos).is_empty());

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
    task_executor jobs;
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
    "open sky reaches the mesher as an air slice", "[world][grid]"
) {
    task_executor jobs;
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
    task_executor jobs;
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
    task_executor jobs;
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
        grid.chunk_to_world_coord(*target) + (local * grid.world_units_per_voxel()), color_ids::air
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
        const bool stalls = vec2i{ctx.cx, ctx.cz} == stalled_ && !released_->load();
        if (stalls) {
            held_.store(true);
        }
        working_.fetch_add(1);
        signal_();
        if (stalls) {
            released_->wait(false);
            held_.store(false);
        }
        inner_->generate(ctx);
        working_.fetch_sub(1);
        signal_();
    }

    [[nodiscard]] auto events() const -> uint32 {
        return events_.load();
    }

    auto wait_past(
        uint32 seen, const chunk_loader& loader
    ) const -> void {
        while (events_.load() == seen) {
            const uint32 held    = held_.load() ? 1U : 0U;
            const uint32 working = working_.load();
            const auto jobs      = loader.get_task_stats();
            if (working > held || jobs.queued > 0) {
                events_.wait(seen);
                return;
            }
            if (jobs.running <= held) {
                return;
            }
            std::this_thread::yield();
        }
    }

private:
    auto signal_() -> void {
        events_.fetch_add(1);
        events_.notify_all();
    }

    std::unique_ptr<terrain_generator> inner_;
    vec2i stalled_;
    const std::atomic<bool>* released_;
    std::atomic<uint32> working_{0};
    std::atomic<uint32> events_{0};
    std::atomic<bool> held_{false};
};

auto release(
    std::atomic<bool>& released
) -> void {
    released.store(true);
    released.notify_all();
}

template <class Done, class Step>
auto step_until(
    const stalling_generator& staller, const chunk_loader& loader, Done&& done, Step&& step
) -> bool {
    return testing::wait_until(done, [&] {
        const uint32 seen = staller.events();
        step();
        if (!done()) {
            staller.wait_past(seen, loader);
        }
    });
}

struct release_on_exit {
    std::atomic<bool>* released;

    ~release_on_exit() {
        release(*released);
    }
};

}  // namespace

TEST_CASE(
    "a column is placed once its four side neighbours are in, whatever the diagonal one does",
    "[world][grid]"
) {
    std::atomic<bool> released{false};

    task_executor jobs{4};
    world w;

    auto& gs = w.system<world_grid_system>();

    auto stalling = std::make_unique<stalling_generator>(
        std::make_unique<perlin_terrain_generator>(shallow_params()),
        vec2i{view_distance + 1, view_distance + 1},
        released
    );
    const auto& staller = *stalling;
    gs.set_grid(std::make_unique<world_grid>(w, 8));
    gs.set_loader(std::make_unique<chunk_loader>(std::move(stalling), jobs));

    const release_on_exit guard{&released};

    const entity viewer =
        w.create().with<transform_component>().with<world_view_component>().get_entity();
    w.edit<world_view_component>(viewer).view_distance = view_distance;

    const vec2i corner{view_distance, view_distance};
    step_until(
        staller, *gs.loader(), [&] { return gs.grid()->has_column(corner); }, [&] { w.step(); }
    );

    REQUIRE(gs.grid()->has_column(corner));
    REQUIRE_FALSE(gs.grid()->has_column(corner + vec2i{1, 1}));
}

// см. docs/architecture/world.md#мировая-сетка
TEST_CASE(
    "an edit beside a column placed over several frames reaches its seam", "[world][grid]"
) {
    std::atomic<bool> released{false};

    task_executor jobs{4};
    world w;

    auto& gs = w.system<world_grid_system>();

    const vec2i late{2, 0};
    const vec2i beside{1, 0};

    auto stalling = std::make_unique<stalling_generator>(
        std::make_unique<perlin_terrain_generator>(shallow_params()), late, released
    );
    const auto& staller = *stalling;
    gs.set_grid(std::make_unique<world_grid>(w, 8));
    gs.set_loader(std::make_unique<chunk_loader>(std::move(stalling), jobs));

    const release_on_exit guard{&released};

    const entity viewer =
        w.create().with<transform_component>().with<world_view_component>().get_entity();
    w.edit<world_view_component>(viewer).view_distance = view_distance;

    const auto settled_apart = [&] {
        return gs.grid()->has_column({0, 0}) && gs.grid()->has_column({1, 1}) &&
            gs.grid()->has_column({1, -1});
    };
    step_until(staller, *gs.loader(), settled_apart, [&] { w.step(); });
    REQUIRE(settled_apart());
    REQUIRE_FALSE(gs.grid()->has_column(beside));

    release(released);
    auto& budget    = w.resource<frame_budget>();
    const auto step = [&] {
        budget.start(0.0F);
        w.step();
    };
    step_until(staller, *gs.loader(), [&] { return gs.grid()->has_column(beside); }, step);
    REQUIRE(gs.grid()->has_column(beside));
    REQUIRE_FALSE(gs.grid()->has_column(late));

    auto& grid       = *gs.grid();
    const int32 seam = ((beside.x + 1) * chunk::size) - 1;
    for (int32 frame = 0; frame < 400; ++frame) {
        gs.loader()->wait_idle();
        step();
        if (grid.has_column(late)) {
            break;
        }
        const voxel wall = frame % 2 == 0 ? voxel{} : voxel{color_ids::gray[8]};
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

namespace {

class slab_generator final : public terrain_generator {
public:
    static constexpr int32 levels = 4;

    auto generate(
        terrain_context& ctx
    ) -> void override {
        for (int32 level = 0; level < levels; ++level) {
            auto draft = vw::content::model_draft::create(vec3i{chunk::size}).value();
            for (int32 z = 0; z < chunk::size; ++z) {
                for (int32 x = 0; x < chunk::size; ++x) {
                    draft.set_voxel({x, 0, z}, voxel{color_ids::green[6]}).value();
                }
            }
            ctx.chunks.push_back({.coord = {ctx.cx, level, ctx.cz}, .voxels = std::move(draft)});
        }
    }
};

}  // namespace

TEST_CASE(
    "columns are placed from the viewer outwards", "[world][grid]"
) {
    constexpr int32 wide_view = 5;

    task_executor jobs;
    world w;

    auto& gs = w.system<world_grid_system>();
    gs.set_grid(std::make_unique<world_grid>(w, 8));
    gs.set_loader(std::make_unique<chunk_loader>(std::make_unique<slab_generator>(), jobs));

    const entity viewer =
        w.create().with<transform_component>().with<world_view_component>().get_entity();
    w.edit<world_view_component>(viewer).view_distance = wide_view;

    std::unordered_map<vec2i, int32> placed_at;
    uint32 backlog    = 0;
    int32 quiet       = 0;
    int32 most_levels = 1;
    for (int32 frame = 0; frame < 4000 && quiet < most_levels + 2; ++frame) {
        w.resource<frame_budget>().start(0.0F);
        w.step();

        bool placed = false;
        gs.grid()->for_each_chunk([&](vec3i coord, const chunk&) {
            const vec2i column{coord.x, coord.z};
            if (placed_at.try_emplace(column, frame).second) {
                placed      = true;
                most_levels = std::max(
                    most_levels, static_cast<int32>(gs.grid()->column_levels(column).size())
                );
            }
        });

        const auto& stats  = gs.get_stats();
        const bool waiting = stats.pending_count > 0 || stats.ready_count > 0;
        quiet              = (waiting || placed) ? 0 : quiet + 1;
        backlog            = std::max(backlog, stats.ready_count);
        if (waiting) {
            gs.loader()->wait_idle();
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
    auto lower = vw::content::model_draft::create({64, 64, 64});
    lower->set_voxel({2, 63, 3}, color_ids::gray[8]).value();
    vw::content::cover_layer payload;
    REQUIRE(payload.set({2, 63, 3}, 3));
    auto source = std::make_shared<vw::content::chunk_volume>(
        w.system<vw::ecs::model_system>().publish_static(std::move(*lower)).value(), payload
    );
    REQUIRE(grid.place_chunk({0, 0, 0}, source) != nullptr);
    REQUIRE(grid.read_cover({0, 0, 0}).empty());
    grid.register_column({0, 0}, {0});
    REQUIRE(grid.cover_at({2, 64, 3}) == 3);
    REQUIRE(grid.plant_cover({2, 64, 3}, 5));
    REQUIRE(grid.place_chunk({0, 0, 0}, source) != nullptr);
    REQUIRE(grid.cover_at({2, 64, 3}) == 5);
    auto upper = vw::content::model_draft::create({64, 64, 64});
    upper->set_voxel({2, 0, 3}, color_ids::gray[8]).value();
    REQUIRE(
        grid.place_chunk(
            {0, 1, 0},
            std::make_shared<vw::content::chunk_volume>(
                w.system<vw::ecs::model_system>().publish_static(std::move(*upper)).value()
            )
        ) != nullptr
    );
    CHECK(grid.cover_at({2, 64, 3}) == 0);
    REQUIRE(grid.cover_import_reports().size() == 1);
    CHECK(grid.cover_import_reports().front().reason == cover_import_reason::terrain);
    CHECK(grid.cover_import_reports().front().source_chunk == vec3i{0, 0, 0});
    grid.register_column({0, 0}, {0, 1});
    grid.set_voxel(vec3i{2, 64, 3} * grid.world_units_per_voxel(), color_ids::air);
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
    auto model = vw::content::model_draft::create({64, 64, 64});
    model->set_voxel({2, 1, 3}, color_ids::gray[8]).value();
    vw::content::cover_layer payload;
    REQUIRE(payload.set({2, 1, 3}, 3));
    auto source = std::make_shared<vw::content::chunk_volume>(
        w.system<vw::ecs::model_system>().publish_static(std::move(*model)).value(), payload
    );
    REQUIRE(grid.place_chunk({0, 0, 0}, source) != nullptr);
    grid.unload_column({0, 0});
    grid.register_column({0, 0}, {0});
    CHECK(grid.cover_at({2, 2, 3}) == 0);
    CHECK(source->cover_payload().form_at({2, 1, 3}) == 3);
}

TEST_CASE(
    "a loader waited idle holds every requested column as completed", "[world][grid]"
) {
    task_executor jobs{2};
    chunk_loader loader{std::make_unique<perlin_terrain_generator>(shallow_params()), jobs};
    for (int32 x = 0; x < 3; ++x) {
        REQUIRE(loader.request({x, 0}));
    }

    loader.wait_idle();

    uint32 completed = 0;
    while (loader.try_pop_completed() != nullptr) {
        ++completed;
    }
    CHECK(completed == 3);
    CHECK(loader.pending_count() == 0);
}

TEST_CASE(
    "every streamed chunk is lit by the sky and its open top is full", "[world][grid][sky_light]"
) {
    task_executor jobs;
    world w;
    settled_grid streamed{w, jobs};
    settle_sky(w);

    const auto& grid = streamed.grid();
    REQUIRE(w.system<world_grid_system>().light_settled());

    std::size_t unlit = 0;
    std::size_t tops  = 0;
    grid.for_each_chunk([&](vec3i coord, const chunk& c) {
        if (c.get_volume()->light(vw::content::light_channel::sky) == nullptr) {
            ++unlit;
            return;
        }
        const auto levels = grid.column_levels(vec2i{coord.x, coord.z});
        if (!levels.empty() && coord.y == levels.back() &&
            c.get_volume()->read_voxels().voxel_at({32, 63, 32}).is_empty()) {
            ++tops;
            CHECK(
                c.get_volume()->light(vw::content::light_channel::sky)->level_at(32, 63, 32) ==
                light_field::max_level
            );
        }
    });

    CHECK(unlit == 0);
    CHECK(tops > 0);
}

TEST_CASE(
    "a voxel put under open sky shades the air below and lifting it restores the light",
    "[world][grid][sky_light]"
) {
    task_executor jobs;
    world w;
    settled_grid streamed{w, jobs};
    settle_sky(w);

    auto& grid        = *w.system<world_grid_system>().grid();
    const auto levels = grid.column_levels(vec2i{0, 0});
    REQUIRE_FALSE(levels.empty());

    const vec3i roof{32, (levels.back() * 64) + 63, 32};
    const vec3i below = roof - vec3i{0, 1, 0};
    REQUIRE(sky_at(grid, roof) == light_field::max_level);
    REQUIRE(sky_at(grid, below) == light_field::max_level);

    grid.set_voxel(roof * grid.world_units_per_voxel(), color_ids::gray[8]);
    REQUIRE_FALSE(
        grid.get_chunk({0, levels.back(), 0})
            ->get_volume()
            ->read_voxels()
            .voxel_at({32, 63, 32})
            .is_empty()
    );
    settle_sky(w);

    CHECK(sky_at(grid, roof) == 0);
    CHECK(sky_at(grid, below) == light_field::max_level - ecs::light_column::sky_falloff);

    grid.set_voxel(roof * grid.world_units_per_voxel(), color_ids::air);
    settle_sky(w);

    CHECK(sky_at(grid, roof) == light_field::max_level);
    CHECK(sky_at(grid, below) == light_field::max_level);
}

TEST_CASE(
    "a cave sealed by a filled box loses all sky light", "[world][grid][sky_light]"
) {
    task_executor jobs;
    world w;
    settled_grid streamed{w, jobs};
    settle_sky(w);

    auto& grid        = *w.system<world_grid_system>().grid();
    const int32 units = grid.world_units_per_voxel();
    const auto levels = grid.column_levels(vec2i{0, 0});
    REQUIRE_FALSE(levels.empty());

    const int32 top = (levels.back() * chunk::size) + chunk::size - 1;
    int32 lowest    = top;
    for (int32 x = 16; x <= 62; x += 2) {
        for (int32 z = 28; z <= 36; z += 2) {
            int32 surface = top;
            while (surface > -150 && grid.get_voxel(vec3i{x, surface, z} * units).is_empty()) {
                --surface;
            }
            lowest = std::min(lowest, surface);
        }
    }
    REQUIRE(lowest > -120);

    const int32 roof  = lowest - 8;
    const int32 floor = roof - 6;
    static_cast<void>(grid.fill_voxels({18, floor, 30}, {61, roof, 34}, voxel{}));
    static_cast<void>(grid.fill_voxels({59, roof, 31}, {61, top, 33}, voxel{}));
    settle_sky(w);

    const vec3i shaft{60, roof - 1, 32};
    const vec3i hall{50, floor + 1, 32};
    REQUIRE(sky_at(grid, shaft) == light_field::max_level);
    REQUIRE(sky_at(grid, hall) > 0);

    static_cast<void>(
        grid.fill_voxels({58, roof + 2, 30}, {62, roof + 4, 34}, voxel{color_ids::gray[8]})
    );
    settle_sky(w);

    CHECK(sky_at(grid, shaft) == 0);
    CHECK(sky_at(grid, hall) == 0);
    CHECK(sky_at(grid, {60, roof + 1, 32}) == 0);

    static_cast<void>(grid.fill_voxels({59, roof, 31}, {61, top, 33}, voxel{}));
    settle_sky(w);
    REQUIRE(sky_at(grid, hall) > 0);

    for (int32 z = 31; z <= 33; ++z) {
        for (int32 x = 59; x <= 61; ++x) {
            grid.set_voxel(vec3i{x, roof + 3, z} * units, color_ids::gray[8]);
        }
    }
    settle_sky(w);

    CHECK(sky_at(grid, shaft) == 0);
    CHECK(sky_at(grid, hall) == 0);
}

TEST_CASE(
    "a lamp put into the world lights the air around it and taking it away darkens it",
    "[world][grid][sky_light]"
) {
    task_executor jobs;
    world w;
    settled_grid streamed{w, jobs};
    settle_sky(w);

    auto& grid        = *w.system<world_grid_system>().grid();
    const auto levels = grid.column_levels(vec2i{0, 0});
    REQUIRE_FALSE(levels.empty());

    const auto block = vw::content::light_channel::block;
    const vec3i lamp_at{32, (levels.back() * 64) + 60, 32};
    const vec3i beside  = lamp_at + vec3i{1, 0, 0};
    const vec3i further = lamp_at + vec3i{0, -2, 3};
    const uint8 lamp    = w.catalog().materials.emission()[material_ids::lamp.value];
    REQUIRE(lamp > 0);
    REQUIRE(light_at(grid, block, beside) == 0);

    grid.set_voxel(
        lamp_at * grid.world_units_per_voxel(), voxel{color_ids::amber[8], material_ids::lamp}
    );
    settle_sky(w);

    CHECK(light_at(grid, block, lamp_at) == lamp);
    CHECK(light_at(grid, block, beside) == lamp - ecs::light_column::block_falloff);
    CHECK(light_at(grid, block, further) == lamp - (5 * ecs::light_column::block_falloff));

    grid.set_voxel(lamp_at * grid.world_units_per_voxel(), color_ids::air);
    settle_sky(w);

    CHECK(light_at(grid, block, lamp_at) == 0);
    CHECK(light_at(grid, block, beside) == 0);
    CHECK(light_at(grid, block, further) == 0);
}

TEST_CASE(
    "a pillar put beside a lamp leaves a shadow and the lamp taken away leaves no light",
    "[world][grid][sky_light]"
) {
    task_executor jobs;
    world w;
    settled_grid streamed{w, jobs};
    settle_sky(w);

    auto& grid        = *w.system<world_grid_system>().grid();
    const auto levels = grid.column_levels(vec2i{0, 0});
    REQUIRE_FALSE(levels.empty());

    const auto block = vw::content::light_channel::block;
    const int32 unit = grid.world_units_per_voxel();
    const vec3i lamp_at{20, (levels.back() * 64) + 60, 15};
    grid.set_voxel(lamp_at * unit, voxel{color_ids::amber[8], material_ids::lamp});
    for (int32 y = -3; y <= 3; ++y) {
        for (int32 z = 20; z <= 21; ++z) {
            for (int32 x = 20; x <= 21; ++x) {
                grid.set_voxel(vec3i{x, lamp_at.y + y, z} * unit, voxel{color_ids::gray[5]});
            }
        }
    }
    settle_sky(w);

    for (int32 z = 22; z < 25; ++z) {
        const vec3i row{0, lamp_at.y, z};
        CHECK(light_at(grid, block, row + vec3i{21, 0, 0}) > 0);
        CHECK(
            light_at(grid, block, row + vec3i{21, 0, 0}) ==
            light_at(grid, block, row + vec3i{20, 0, 0}) - 1
        );
        CHECK(
            light_at(grid, block, row + vec3i{21, 0, 0}) ==
            light_at(grid, block, row + vec3i{22, 0, 0}) - 1
        );
    }

    grid.set_voxel(lamp_at * unit, color_ids::air);
    settle_sky(w);

    int32 lit = 0;
    for (int32 z = 10; z < 30; ++z) {
        for (int32 x = 10; x < 30; ++x) {
            lit += light_at(grid, block, {x, lamp_at.y, z}) > 0 ? 1 : 0;
        }
    }
    CHECK(lit == 0);
}

auto place_brazier(
    world& w, vec3i voxel, float32 range
) -> entity {
    const int32 unit = w.system<world_grid_system>().grid()->world_units_per_voxel();
    const entity brazier =
        w.create().with<transform_component>().with<light_seed_component>().get_entity();
    w.edit<transform_component>(brazier).set_position(
        vec3f{
            static_cast<float32>(voxel.x),
            static_cast<float32>(voxel.y),
            static_cast<float32>(voxel.z)
        } * static_cast<float32>(unit) +
        vec3f{static_cast<float32>(unit) * 0.5F}
    );
    w.edit<light_seed_component>(brazier).range = range;
    return brazier;
}

auto top_air(
    world_grid& grid
) -> vec3i {
    const auto levels = grid.column_levels(vec2i{0, 0});
    REQUIRE_FALSE(levels.empty());
    return {32, (levels.back() * 64) + 60, 32};
}

TEST_CASE(
    "a brazier lights the field around it and taking it away darkens it",
    "[world][grid][light_seed]"
) {
    task_executor jobs;
    world w;
    settled_grid streamed{w, jobs};
    settle_sky(w);

    auto& grid              = *w.system<world_grid_system>().grid();
    const auto block        = vw::content::light_channel::block;
    const vec3i flame       = top_air(grid);
    const vec3i further     = flame + vec3i{0, -2, 3};
    constexpr float32 range = 7.0F;
    constexpr uint8 level   = light_level_of(range);

    const entity brazier = place_brazier(w, flame, range);
    settle_sky(w);

    CHECK(light_at(grid, block, flame) == level);
    CHECK(light_at(grid, block, flame + vec3i{1, 0, 0}) == level - light_column::block_falloff);
    CHECK(light_at(grid, block, further) == level - (5 * light_column::block_falloff));
    CHECK(light_at(grid, block, flame + vec3i{0, 0, 7}) == 0);

    w.destroy(brazier);
    settle_sky(w);

    CHECK(light_at(grid, block, flame) == 0);
    CHECK(light_at(grid, block, further) == 0);
}

TEST_CASE(
    "taking one brazier away keeps the light of the one beside it", "[world][grid][light_seed]"
) {
    task_executor jobs;
    world w;
    settled_grid streamed{w, jobs};
    settle_sky(w);

    auto& grid              = *w.system<world_grid_system>().grid();
    const auto block        = vw::content::light_channel::block;
    const vec3i first       = top_air(grid);
    const vec3i other       = first + vec3i{4, 0, 0};
    constexpr float32 range = 6.0F;
    constexpr uint8 level   = light_level_of(range);

    const entity near = place_brazier(w, first, range);
    place_brazier(w, other, range);
    settle_sky(w);
    REQUIRE(
        light_at(grid, block, first + vec3i{2, 0, 0}) == level - (2 * light_column::block_falloff)
    );
    REQUIRE(
        light_at(grid, block, first + vec3i{2, 0, 1}) == level - (3 * light_column::block_falloff)
    );

    w.destroy(near);
    settle_sky(w);

    CHECK(light_at(grid, block, other) == level);
    CHECK(
        light_at(grid, block, first + vec3i{2, 0, 0}) == level - (2 * light_column::block_falloff)
    );
    CHECK(light_at(grid, block, first) == level - (4 * light_column::block_falloff));
    CHECK(
        light_at(grid, block, first - vec3i{1, 0, 0}) == level - (5 * light_column::block_falloff)
    );
    CHECK(
        light_at(grid, block, first + vec3i{2, 0, 1}) == level - (3 * light_column::block_falloff)
    );
}

TEST_CASE(
    "a moved brazier leaves the old place dark and a dimmed one lights less",
    "[world][grid][light_seed]"
) {
    task_executor jobs;
    world w;
    settled_grid streamed{w, jobs};
    settle_sky(w);

    auto& grid              = *w.system<world_grid_system>().grid();
    const auto block        = vw::content::light_channel::block;
    const vec3i first       = top_air(grid);
    const vec3i moved       = first + vec3i{4, 0, 0};
    constexpr float32 range = 6.0F;
    constexpr uint8 level   = light_level_of(range);

    const entity brazier = place_brazier(w, first, range);
    settle_sky(w);
    REQUIRE(light_at(grid, block, first) == level);

    const int32 unit = grid.world_units_per_voxel();
    w.edit<transform_component>(brazier).set_position(
        vec3f{
            static_cast<float32>(moved.x),
            static_cast<float32>(moved.y),
            static_cast<float32>(moved.z)
        } * static_cast<float32>(unit) +
        vec3f{static_cast<float32>(unit) * 0.5F}
    );
    settle_sky(w);

    CHECK(light_at(grid, block, moved) == level);
    CHECK(light_at(grid, block, first) == level - (4 * light_column::block_falloff));
    CHECK(
        light_at(grid, block, first - vec3i{1, 0, 0}) == level - (5 * light_column::block_falloff)
    );

    constexpr float32 dimmed                    = 3.0F;
    w.edit<light_seed_component>(brazier).range = dimmed;
    settle_sky(w);

    CHECK(light_at(grid, block, moved) == light_level_of(dimmed));
    CHECK(
        light_at(grid, block, moved + vec3i{0, 0, 2}) ==
        light_level_of(dimmed) - (2 * light_column::block_falloff)
    );
    CHECK(light_at(grid, block, moved + vec3i{0, 0, 3}) == 0);

    w.edit<light_seed_component>(brazier).range = 0.0F;
    settle_sky(w);

    CHECK(light_at(grid, block, moved) == 0);
    CHECK(light_at(grid, block, moved + vec3i{0, 0, 3}) == 0);
}

TEST_CASE(
    "a brazier standing before the world is lit bakes in and crosses into the next column",
    "[world][grid][light_seed]"
) {
    vec3i flame{};
    {
        task_executor probe_jobs;
        world probe;
        settled_grid probed{probe, probe_jobs};
        flame   = top_air(*probe.system<world_grid_system>().grid());
        flame.x = 63;
    }

    task_executor jobs;
    world w;
    constexpr float32 range = 4.0F;
    constexpr uint8 level   = light_level_of(range);
    const int32 unit        = 8;

    const entity brazier =
        w.create().with<transform_component>().with<light_seed_component>().get_entity();
    w.edit<transform_component>(brazier).set_position(
        vec3f{
            static_cast<float32>(flame.x),
            static_cast<float32>(flame.y),
            static_cast<float32>(flame.z)
        } * static_cast<float32>(unit) +
        vec3f{static_cast<float32>(unit) * 0.5F}
    );
    w.edit<light_seed_component>(brazier).range = range;

    settled_grid streamed{w, jobs};
    settle_sky(w);

    auto& grid       = *w.system<world_grid_system>().grid();
    const auto block = vw::content::light_channel::block;
    CHECK(light_at(grid, block, flame) == level);
    CHECK(
        light_at(grid, block, flame + vec3i{2, 0, 0}) == level - (2 * light_column::block_falloff)
    );
}

TEST_CASE(
    "glow without emission lights nothing", "[world][grid][sky_light]"
) {
    task_executor jobs;
    world w;
    settled_grid streamed{w, jobs};
    settle_sky(w);

    auto& grid        = *w.system<world_grid_system>().grid();
    const auto levels = grid.column_levels(vec2i{0, 0});
    REQUIRE_FALSE(levels.empty());

    const vec3i rune_at{32, (levels.back() * 64) + 60, 32};
    grid.set_voxel(
        rune_at * grid.world_units_per_voxel(), voxel{color_ids::blue[7], material_ids::glow}
    );
    settle_sky(w);

    CHECK(light_at(grid, vw::content::light_channel::block, rune_at) == 0);
    CHECK(light_at(grid, vw::content::light_channel::block, rune_at + vec3i{1, 0, 0}) == 0);
}

TEST_CASE(
    "a relight wave keeps to its budget each tick and still settles", "[world][grid][sky_light]"
) {
    task_executor jobs;
    world w;
    settled_grid streamed{w, jobs};
    settle_sky(w);

    auto& gs                                = w.system<world_grid_system>();
    gs.get_light_settings().voxels_per_tick = 16;

    auto& grid        = *gs.grid();
    const auto levels = grid.column_levels(vec2i{0, 0});
    REQUIRE_FALSE(levels.empty());
    const vec3i roof{32, (levels.back() * 64) + 63, 32};

    grid.set_voxel(roof * grid.world_units_per_voxel(), color_ids::gray[8]);

    int32 ticks = 0;
    w.update(0.016F);
    for (; ticks < 4000 && !gs.light_settled(); ++ticks) {
        CHECK(gs.get_stats().light_relit <= 16);
        w.update(0.016F);
    }

    CHECK(ticks > 1);
    CHECK(gs.light_settled());
    CHECK(sky_at(grid, roof) == 0);
    CHECK(
        sky_at(grid, roof - vec3i{0, 1, 0}) ==
        light_field::max_level - ecs::light_column::sky_falloff
    );
}
