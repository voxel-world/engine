#include <catch2/catch_test_macros.hpp>

import std;

import vw.core;
import vw.world.content;
import vw.world;
import vw.game.worldgen;
import vw.testing;

using namespace vw;
using namespace vw::ecs;
using namespace vw::game;

namespace {

constexpr int32 view_distance = 2;
constexpr int32 grid_units    = 8;

constexpr residency_shells test_shells{
    .near      = {.radius = 1, .half_height = 1},
    .visible   = {.radius = view_distance, .half_height = 4},
    .far_tiles = 1,
};

auto tiles_of(
    std::unique_ptr<terrain_generator> generator, task_executor& jobs
) -> std::unique_ptr<tile_generator> {
    return std::make_unique<tile_generator>(
        vw::content::world_store::in_memory({}, {}), std::move(generator), jobs, grid_units
    );
}

auto settle_streaming(
    world& w, int32 max_frames = 4000
) -> bool {
    auto& gs    = w.system<world_grid_system>();
    int32 quiet = 0;
    for (int32 frame = 0; frame < max_frames && quiet < 4; ++frame) {
        w.update(0.016F);
        const bool waiting = !gs.streaming_settled() || !gs.light_settled();
        quiet              = waiting ? 0 : quiet + 1;
        if (waiting && gs.status().tiles_pending > 0) {
            gs.generator()->wait_idle();
        }
    }
    return quiet >= 4;
}

auto top_level(
    const world_grid& grid, vec2i column
) -> int32 {
    const auto levels = grid.column_levels(column);
    REQUIRE_FALSE(levels.empty());
    return levels.back();
}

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
        w.edit<world_view_component>(viewer_).shells = test_shells;

        settle();
    }

    auto install(
        const perlin_terrain_generator::params& params
    ) -> void {
        auto& gs = world_->system<world_grid_system>();

        gs.set_grid(std::make_unique<world_grid>(*world_, grid_units));
        gs.set_generator(tiles_of(std::make_unique<perlin_terrain_generator>(params), *executor_));
        first_seen_.clear();
    }

    auto settle() -> void {
        auto& gs = world_->system<world_grid_system>();

        int32 quiet = 0;

        for (int32 frame = 0; frame < max_frames && quiet < quiet_frames_(); ++frame) {
            world_->update(0.016F);
            observe_();

            const bool waiting = !gs.streaming_settled() || !gs.light_settled();
            quiet              = (waiting || placed_this_frame_ > 0) ? 0 : quiet + 1;

            if (waiting && placed_this_frame_ == 0 && gs.status().tiles_pending > 0) {
                gs.generator()->wait_idle();
            } else if (waiting && placed_this_frame_ == 0 && gs.get_stats().reads_pending > 0) {
                std::this_thread::sleep_for(std::chrono::microseconds{200});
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
                static_cast<float32>(column.x * chunk::size * grid_units),
                0.0F,
                static_cast<float32>(column.z * chunk::size * grid_units)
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

auto sky_at(
    world_grid& grid, vec3i cell
) -> int32 {
    const vec3i chunk{cell.x >> 6, cell.y >> 6, cell.z >> 6};
    const auto* held = grid.get_chunk(chunk);
    if (held == nullptr || held->get_volume()->light() == nullptr) {
        return -1;
    }
    return held->get_volume()->light()->level_at(cell.x & 63, cell.y & 63, cell.z & 63);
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

// см. docs/architecture/world.md#резидентность
TEST_CASE(
    "an edited chunk that leaves the view is saved, released and read back with its edits",
    "[world][grid]"
) {
    task_executor jobs;
    world w;
    const auto baseline_handles =
        ::vw::content::model_diagnostics::inspect(w.system<model_system>().store()).active_handles;
    settled_grid streamed{w, jobs};
    auto& gs     = w.system<world_grid_system>();
    auto& models = w.system<model_system>();
    gs.set_saver(std::make_unique<chunk_saver>(gs.generator()->store(), jobs));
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
    const entity previous_owner  = placed->get_entity();
    const auto previous_resource = placed->get_model();
    const auto previous_bridge   = placed->get_volume();
    settle_sky(w);

    streamed.move_to({6, 0, 0});
    gs.saver()->wait();

    CHECK(grid.find_chunk(coord) == nullptr);
    CHECK_FALSE(w.registry().alive(previous_owner));
    CHECK_FALSE(previous_resource.valid());
    CHECK_FALSE(previous_bridge->read_voxels().valid());
    CHECK(gs.saver()->stats().chunks_saved > 0);
    CHECK(gs.saver()->stats().failures == 0);

    streamed.move_to({0, 0, 0});

    const auto* returned = grid.find_chunk(coord);
    REQUIRE(returned != nullptr);
    CHECK(returned->get_volume().get() != previous_bridge.get());
    CHECK(returned->get_entity() != previous_owner);
    CHECK(returned->get_model().read()->voxel_at(local).color == color_ids::gray[8]);
    CHECK(returned->get_model().read()->state_at(local) == voxel_state{9});
    CHECK(grid.cover_at(occupied) == 5);
    CHECK(grid.cover_at(removed_occupied) == 0);
    CHECK(grid.export_cover_payload(coord).form_at(local) == 5);
    CHECK(grid.export_cover_payload(coord).form_at(local + vec3i{1, 0, 0}) == 0);
    CHECK(
        ::vw::content::model_diagnostics::inspect(models.store()).active_handles >=
        grid.chunk_count()
    );

    streamed.move_to({6, 0, 0});
    gs.shutdown();
    CHECK(::vw::content::model_diagnostics::inspect(models.store()).active_leases == 0);
    CHECK(
        ::vw::content::model_diagnostics::inspect(models.store()).active_handles == baseline_handles
    );
    CHECK(::vw::content::model_diagnostics::inspect(models.store()).live_roots == 0);
}

TEST_CASE(
    "a dark directory record is air without sky and an erased record becomes air", "[world][grid]"
) {
    world w;
    world_grid grid{w, 1};
    vw::content::tile_directory directory;
    auto& column = directory.column_of(*vw::content::chunk_slot({1, 0, 1}));
    column.set_data(0);
    column.set_dark(3);
    grid.set_tile_directory({0, 0}, directory);

    CHECK(grid.chunk_kind({1, 0, 1}) == world_chunk_kind::unknown);
    CHECK(grid.chunk_kind({1, 3, 1}) == world_chunk_kind::air);
    CHECK(grid.absent_sky({1, 3, 1}) == 0);
    CHECK(grid.absent_sky({1, 2, 1}) == light_field::max_level);
    CHECK(grid.absent_sky({1, 4, 1}) == light_field::max_level);
    CHECK(grid.absent_sky({1, -1, 1}) == 0);

    const auto light_of = [&](vec3i coord) {
        const auto* made = grid.ensure_chunk(coord);
        REQUIRE(made != nullptr);
        const auto* field = made->get_volume()->light();
        REQUIRE(field != nullptr);
        REQUIRE(field->is_uniform());
        return field->uniform_level();
    };
    CHECK(light_of({1, 3, 1}) == 0);
    CHECK(light_of({1, 4, 1}) == light_field::max_level);

    CHECK(grid.forget_record({1, 0, 1}));
    CHECK(grid.chunk_kind({1, 0, 1}) == world_chunk_kind::air);
    CHECK_FALSE(grid.forget_record({1, 0, 1}));
    CHECK_FALSE(grid.forget_record({1, 3, 1}));
}

TEST_CASE(
    "a chunk whose saved slot was erased comes back as known air", "[world][grid]"
) {
    task_executor jobs;
    world w;
    settled_grid streamed{w, jobs};
    auto& gs = w.system<world_grid_system>();
    gs.set_saver(std::make_unique<chunk_saver>(gs.generator()->store(), jobs));
    auto& grid        = *gs.grid();
    const auto levels = grid.column_levels({0, 0});
    REQUIRE_FALSE(levels.empty());
    const vec3i coord{0, levels.back() + 1, 0};
    REQUIRE(gs.planner().is_near(coord));
    const vec3i cell     = coord * chunk::size + vec3i{8, 8, 8};
    const vec3i position = cell * grid.world_units_per_voxel();
    {
        auto edit = grid.begin_edit();
        REQUIRE(edit);
        REQUIRE(edit->set_voxel(cell, color_ids::gray[8]));
        REQUIRE(edit->commit());
    }
    settle_sky(w);
    REQUIRE(grid.find_chunk(coord) != nullptr);
    grid.set_voxel(position, color_ids::air);
    settle_sky(w);

    streamed.move_to({6, 0, 0});
    gs.saver()->wait();
    REQUIRE(grid.find_chunk(coord) == nullptr);
    REQUIRE(grid.has_column({0, 0}));
    REQUIRE(grid.chunk_kind(coord) == world_chunk_kind::unknown);
    const auto slot  = *vw::content::chunk_slot(coord);
    const auto store = gs.generator()->store();
    REQUIRE(store->update_tile(vw::content::tile_of_chunk(coord), [&](auto& image) {
        std::erase_if(image.chunks, [&](const auto& held) { return held.slot == slot; });
    }));
    const auto image = store->load_tile(vw::content::tile_of_chunk(coord));
    REQUIRE(image);
    REQUIRE(*image);
    REQUIRE((*image)->find(slot) == nullptr);

    streamed.move_to({0, 0, 0});
    CHECK(grid.chunk_kind(coord) != world_chunk_kind::unknown);
    CHECK(gs.streaming_settled());
    CHECK_FALSE(gs.status().loading);
}

TEST_CASE(
    "world teardown after moving away releases every terrain lease", "[world][grid]"
) {
    task_executor jobs;
    {
        world w;
        settled_grid streamed{w, jobs};
        streamed.move_to({6, 0, 0});
        REQUIRE(w.system<world_grid_system>().grid()->chunk_count() > 0);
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
    "buried rock costs no chunk and still reads as rock", "[world][grid][stone]"
) {
    task_executor jobs;
    world w;
    const settled_grid settled{w, jobs};

    const auto& gs   = w.system<world_grid_system>();
    const auto& grid = *gs.grid();

    const auto open_beside = [&](vec3i coord) {
        return std::ranges::any_of(spatial::cube::faces, [&](spatial::cube::face face) {
            const vec3i at    = coord + spatial::cube::normal_offset(face);
            const auto* other = grid.find_chunk(at);
            return other != nullptr ? !other->get_volume()->closes_face(
                                          spatial::cube::opposite(face),
                                          w.catalog().materials.swaying()
                                      ) :
                                      grid.chunk_kind(at) == world_chunk_kind::air;
        });
    };

    std::size_t absent = 0;
    gs.planner().for_each_visible([&](vec3i coord) {
        if (grid.chunk_kind(coord) != world_chunk_kind::stone) {
            return;
        }
        ++absent;
        INFO("chunk " << coord.x << "," << coord.y << "," << coord.z);
        REQUIRE_FALSE(open_beside(coord));
        REQUIRE_FALSE(grid.has_chunk(coord));
        const vec3i cell = (coord * chunk::size) + vec3i{5, 6, 7};
        REQUIRE_FALSE(grid.matter_at(cell).is_empty());
        REQUIRE_FALSE(grid.get_color(cell * grid.world_units_per_voxel()).is_empty());
        REQUIRE(grid.absent_sky(coord) == 0);
        REQUIRE(grid_voxels{grid}.solid_at(cell));
    });
    REQUIRE(absent > 0);

    grid.for_each_chunk([&](vec3i coord, const chunk& c) {
        INFO("chunk " << coord.x << "," << coord.y << "," << coord.z);
        REQUIRE((c.is_drawn() || !c.is_solid()));
    });
}

TEST_CASE(
    "digging absent rock makes the chunk and bares its neighbours", "[world][grid][stone]"
) {
    task_executor jobs;
    world w;
    const settled_grid settled{w, jobs};

    auto& gs   = w.system<world_grid_system>();
    auto& grid = *gs.grid();

    const vec3i east_step{1, 0, 0};
    std::optional<vec3i> target;
    gs.planner().for_each_visible([&](vec3i coord) {
        if (!target && grid.chunk_kind(coord) == world_chunk_kind::stone &&
            grid.chunk_kind(coord + east_step) == world_chunk_kind::stone) {
            target = coord;
        }
    });
    REQUIRE(target.has_value());

    constexpr int32 last = chunk::size - 1;
    const vec3i middle   = (*target * chunk::size) + vec3i{32, 32, 32};
    const vec3i seam     = (*target * chunk::size) + vec3i{last, 20, 30};
    const auto scale     = grid.world_units_per_voxel();

    grid.set_voxel(middle * scale, color_ids::air);
    REQUIRE(grid.matter_at(middle).is_empty());
    REQUIRE_FALSE(grid.matter_at(middle + vec3i{1, 0, 0}).is_empty());
    REQUIRE(grid.has_chunk(*target));
    REQUIRE_FALSE(grid.has_chunk(*target + east_step));

    grid.set_voxel(seam * scale, color_ids::air);
    REQUIRE(grid.matter_at(seam).is_empty());

    const auto* digger = grid.find_chunk(*target);
    const auto* east   = grid.find_chunk(*target + east_step);
    REQUIRE(digger != nullptr);
    REQUIRE(east != nullptr);
    REQUIRE(digger->is_drawn());
    REQUIRE(east->is_drawn());
    REQUIRE(east->is_bared_stone());
    REQUIRE(east->get_volume()->has_boundary_slice(spatial::cube::face::neg_x));
    REQUIRE_FALSE(east->get_volume()->is_boundary_solid(spatial::cube::face::neg_x, 0, 20, 30));
    REQUIRE(east->get_volume()->is_boundary_solid(spatial::cube::face::neg_x, 0, 21, 30));

    const auto rock = grid.matter_at(seam + east_step);
    static_cast<void>(grid.unload_chunk(*target + east_step));
    REQUIRE(grid.chunk_kind(*target + east_step) == world_chunk_kind::stone);
    REQUIRE(grid.matter_at(seam + east_step) == rock);
    static_cast<void>(grid.unload_chunk(*target));
    REQUIRE(grid.chunk_kind(*target) == world_chunk_kind::unknown);
}

TEST_CASE(
    "a column record keeps runs of rock apart from data and dark air", "[world][grid][stone]"
) {
    using vw::content::column_record;
    const voxel grey{color_ids::gray[4]};
    const voxel pale{color_ids::gray[10]};
    column_record column;
    for (int32 y = -64; y <= 63; ++y) {
        column.set_stone(y, grey);
    }
    CHECK(column.stone().count() == 128);
    CHECK_FALSE(column.air().any());
    column.set_stone(5, pale);
    column.set_data(0);
    column.set_air(63);
    CHECK(column.stone_at(4) == grey);
    CHECK(column.stone_at(5) == pale);
    CHECK(column.stone_at(6) == grey);
    CHECK(column.stone_at(0).is_empty());
    CHECK(column.stone_at(63).is_empty());
    CHECK(column.data().count() == 1);
    CHECK(column.air().count() == 1);
    column.set_stone(-64, pale);
    CHECK(column.stone_at(-64) == pale);
    CHECK(column.stone_at(-63) == grey);
    column.set_dark(63);
    column.set_dark(0);
    CHECK(column.is_dark(63));
    CHECK_FALSE(column.is_dark(0));
    CHECK(column.data().lowest() == 0);
    CHECK(vw::content::level_set{}.lowest() == std::nullopt);
}

TEST_CASE(
    "rock beside known air is read as data", "[world][grid][stone]"
) {
    world w;
    world_grid grid{w, 1};
    const voxel grey{color_ids::gray[4]};
    vw::content::tile_directory hill;
    vw::content::tile_directory pit;
    for (int32 z = 0; z < vw::content::tile_chunks; ++z) {
        for (int32 x = 0; x < vw::content::tile_chunks; ++x) {
            for (int32 y = vw::content::world_chunk_min_y; y <= 0; ++y) {
                hill.column_of(*vw::content::chunk_slot({x, y, z})).set_stone(y, grey);
                if (y <= -10) {
                    pit.column_of(*vw::content::chunk_slot({x, y, z})).set_stone(y, grey);
                }
            }
        }
    }
    const int32 edge = vw::content::tile_chunks - 1;
    grid.set_tile_directory({0, 0}, hill);
    CHECK(grid.chunk_kind({3, 0, 3}) == world_chunk_kind::unknown);
    CHECK(grid.chunk_kind({3, -1, 3}) == world_chunk_kind::stone);
    CHECK(grid.chunk_kind({edge, -5, 3}) == world_chunk_kind::stone);
    CHECK(grid.chunk_kind({3, vw::content::world_chunk_min_y, 3}) == world_chunk_kind::stone);

    grid.set_tile_directory({1, 0}, pit);
    CHECK(grid.chunk_kind({edge, -5, 3}) == world_chunk_kind::unknown);
    CHECK(grid.chunk_kind({edge - 1, -5, 3}) == world_chunk_kind::stone);
    CHECK(grid.chunk_kind({edge, -10, 3}) == world_chunk_kind::stone);
}

TEST_CASE(
    "the apron is read but not placed", "[world][grid]"
) {
    task_executor jobs;
    world w;
    const settled_grid settled{w, jobs};

    const auto& grid    = settled.grid();
    const auto& gs      = w.system<world_grid_system>();
    const auto& planner = gs.planner();

    std::size_t outside = 0;
    grid.for_each_chunk([&](vec3i coord, const chunk&) {
        if (!planner.is_visible(coord)) {
            ++outside;
        }
    });
    REQUIRE(grid.chunk_count() > 0);
    REQUIRE(outside == 0);
    REQUIRE(gs.memory_stats().staged_chunks > 0);
    REQUIRE(gs.status().visible_ready);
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
        if (grid.chunk_kind(coord + vec3i{0, 1, 0}) != world_chunk_kind::air) {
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

class stalling_decorator final : public tile_decorator {
public:
    stalling_decorator(
        int32 stalled_from, std::atomic<bool>& released
    )
        : stalled_from_{stalled_from}, released_{&released} {}

    auto decorate(
        vw::content::tile_coord tile, std::span<terrain_column_draft>
    ) -> void override {
        if (tile.x >= stalled_from_) {
            released_->wait(false);
        }
    }

private:
    int32 stalled_from_;
    std::atomic<bool>* released_;
};

auto release(
    std::atomic<bool>& released
) -> void {
    released.store(true);
    released.notify_all();
}

struct release_on_exit {
    std::atomic<bool>* released;

    ~release_on_exit() {
        release(*released);
    }
};

}  // namespace

// см. docs/architecture/world.md#резидентность
TEST_CASE(
    "a chunk beside a late tile is placed blind and its seam is filled when the tile comes",
    "[world][grid]"
) {
    std::atomic<bool> released{false};
    task_executor jobs{4};
    world w;
    auto& gs = w.system<world_grid_system>();

    constexpr int32 tile_edge = vw::content::tile_chunks;
    gs.set_grid(std::make_unique<world_grid>(w, grid_units));
    auto tiles = tiles_of(std::make_unique<perlin_terrain_generator>(shallow_params()), jobs);
    tiles->set_decorator(std::make_shared<stalling_decorator>(1, released));
    gs.set_generator(std::move(tiles));
    const release_on_exit guard{&released};

    const vec3i viewer_column{tile_edge - 1 - view_distance, 0, 0};
    const entity viewer =
        w.create().with<transform_component>().with<world_view_component>().get_entity();
    w.edit<world_view_component>(viewer).shells = test_shells;
    w.edit<transform_component>(viewer).set_position(
        vec3f{
            (static_cast<float32>(viewer_column.x) + 0.5F) *
                static_cast<float32>(chunk::size * grid_units),
            0.0F,
            0.5F * static_cast<float32>(chunk::size * grid_units)
        }
    );

    const auto visible_placed = [&] {
        w.update(0.016F);
        return gs.status().visible_ready;
    };
    REQUIRE(testing::wait_until(visible_placed, [] {
        std::this_thread::sleep_for(std::chrono::milliseconds{1});
    }));

    auto& grid        = *gs.grid();
    const vec2i edge  = {tile_edge - 1, 0};
    const auto levels = grid.column_levels(edge);
    REQUIRE_FALSE(levels.empty());
    REQUIRE_FALSE(grid.has_tile({1, 0}));
    for (const int32 level : levels) {
        REQUIRE(grid.find_chunk({edge.x, level, edge.y}) != nullptr);
    }

    release(released);
    REQUIRE(
        testing::wait_until(
            [&] {
                w.update(0.016F);
                return grid.has_tile({1, 0});
            },
            [] { std::this_thread::sleep_for(std::chrono::milliseconds{1}); }
        )
    );
    REQUIRE(settle_streaming(w));

    for (const int32 level : grid.column_levels(edge)) {
        const vec3i coord{edge.x, level, edge.y};
        if (grid.chunk_kind(coord + vec3i{1, 0, 0}) != world_chunk_kind::data) {
            continue;
        }
        const auto& volume = *grid.find_chunk(coord)->get_volume();
        INFO("level " << level);
        REQUIRE(volume.has_boundary_slice(spatial::cube::face::pos_x));
        const auto kept = volume.get_boundary_face(spatial::cube::face::pos_x).rows;
        grid.refresh_chunk(coord);
        CHECK(kept == volume.get_boundary_face(spatial::cube::face::pos_x).rows);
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
    "chunks are placed from the viewer outwards", "[world][grid]"
) {
    constexpr int32 wide_view = 5;

    task_executor jobs;
    world w;

    auto store = vw::content::world_store::in_memory({}, {});
    {
        tile_generator ahead{store, std::make_unique<slab_generator>(), jobs, grid_units};
        for (int32 tz = -1; tz <= 0; ++tz) {
            for (int32 tx = -1; tx <= 0; ++tx) {
                REQUIRE(ahead.request({tx, tz}));
            }
        }
        ahead.wait_idle();
    }

    auto& gs = w.system<world_grid_system>();
    gs.set_grid(std::make_unique<world_grid>(w, grid_units));
    gs.set_generator(
        std::make_unique<tile_generator>(
            store, std::make_unique<slab_generator>(), jobs, grid_units
        )
    );

    const entity viewer =
        w.create().with<transform_component>().with<world_view_component>().get_entity();
    w.edit<world_view_component>(viewer).shells = {
        .near      = {.radius = 1, .half_height = 1},
        .visible   = {.radius = wide_view, .half_height = 4},
        .far_tiles = 1,
    };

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
        const bool waiting = !gs.streaming_settled();
        quiet              = (waiting || placed) ? 0 : quiet + 1;
        backlog            = std::max(backlog, stats.ready_count + stats.reads_pending);
        if (waiting && gs.status().tiles_pending > 0) {
            gs.generator()->wait_idle();
        }
    }

    INFO("deepest backlog of ready and read chunks " << backlog);
    if (backlog <= 20) {
        SKIP("the workers were too slow to queue chunks up, so nothing chose their order");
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
        if (c.get_volume()->light() == nullptr) {
            ++unlit;
            return;
        }
        if (grid.chunk_kind(coord + vec3i{0, 1, 0}) == world_chunk_kind::air &&
            c.get_volume()->read_voxels().voxel_at({32, 63, 32}).is_empty()) {
            ++tops;
            CHECK(c.get_volume()->light()->level_at(32, 63, 32) == light_field::max_level);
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

auto top_air(
    world_grid& grid
) -> vec3i {
    const auto levels = grid.column_levels(vec2i{0, 0});
    REQUIRE_FALSE(levels.empty());
    return {32, (levels.back() * 64) + 60, 32};
}

TEST_CASE(
    "a glowing voxel leaves the sky light around it alone", "[world][grid][sky_light]"
) {
    task_executor jobs;
    world w;
    settled_grid streamed{w, jobs};
    settle_sky(w);

    auto& grid          = *w.system<world_grid_system>().grid();
    const vec3i lamp_at = top_air(grid);
    grid.set_voxel(
        lamp_at * grid.world_units_per_voxel(), voxel{color_ids::amber[8], material_ids::lamp}
    );
    settle_sky(w);

    CHECK(sky_at(grid, lamp_at) == 0);
    CHECK(sky_at(grid, lamp_at + vec3i{1, 0, 0}) == light_field::max_level);
    CHECK(w.catalog().materials.emission()[material_ids::lamp.value] > 0);
    CHECK(w.catalog().materials.emission()[material_ids::glow.value] == 0);
}

TEST_CASE(
    "a new generator keeps the relight of an edit made before it", "[world][grid][sky_light]"
) {
    task_executor jobs;
    world w;
    settled_grid streamed{w, jobs};
    settle_sky(w);

    auto& gs         = w.system<world_grid_system>();
    auto& grid       = *gs.grid();
    const vec3i roof = top_air(grid);
    REQUIRE(sky_at(grid, roof) == light_field::max_level);

    grid.fill_voxels(roof - vec3i{4, 0, 4}, roof + vec3i{4, 0, 4}, voxel{color_ids::gray[4]});
    gs.set_generator(tiles_of(std::make_unique<perlin_terrain_generator>(shallow_params()), jobs));
    REQUIRE(settle_streaming(w));
    settle_sky(w);

    CHECK(gs.light_settled());
    CHECK(sky_at(grid, roof) == 0);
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
