#include <catch2/catch_test_macros.hpp>

import std;

import vw.core;
import vw.world.content;
import vw.world;
import vw.game.worldgen;
import vw.testing;
import vw.testing.scratch;

using namespace vw;
using namespace vw::ecs;
using namespace vw::game;

namespace {

using vw::content::light_field;
using vw::content::top_map;

constexpr int32 side       = chunk::size;
constexpr int32 grid_units = 8;
constexpr uint8 full       = light_field::max_level;
constexpr uint8 solid_mark = 0xFF;
constexpr voxel brick{color_ids::gray[8]};

struct chunk_box {
    vec3i low{};
    vec3i high{};
};

class reference_sky {
public:
    explicit reference_sky(
        const chunk_box& box, int32 margin = 0
    )
        : low_{(box.low * side) - vec3i{margin, margin, margin}}
        , size_{((box.high - box.low + vec3i{1}) * side) + vec3i{2 * margin, margin, 2 * margin}}
        , cells_(
              static_cast<std::size_t>(size_.x) * static_cast<std::size_t>(size_.y) *
                  static_cast<std::size_t>(size_.z),
              0
          ) {}

    auto put(
        vec3i chunk_coord, const content::model_view& voxels
    ) -> void {
        const vec3i base = (chunk_coord * side) - low_;
        const vec3i from{std::max(-base.x, 0), std::max(-base.y, 0), std::max(-base.z, 0)};
        const vec3i to{
            std::min(size_.x - base.x, side),
            std::min(size_.y - base.y, side),
            std::min(size_.z - base.z, side)
        };
        uint8* cells = cells_.data();
        for (int32 y = from.y; y < to.y; ++y) {
            for (int32 z = from.z; z < to.z; ++z) {
                uint8* row = cells + at_(base + vec3i{0, y, z});
                for (int32 x = from.x; x < to.x; ++x) {
                    if (!voxels.voxel_at({x, y, z}).is_empty()) {
                        row[x] = solid_mark;
                    }
                }
            }
        }
    }

    auto fill(
        vec3i from, vec3i to, bool solid
    ) -> void {
        for (int32 y = std::max(from.y, 0); y <= std::min(to.y, size_.y - 1); ++y) {
            for (int32 z = std::max(from.z, 0); z <= std::min(to.z, size_.z - 1); ++z) {
                for (int32 x = std::max(from.x, 0); x <= std::min(to.x, size_.x - 1); ++x) {
                    cells_[at_({x, y, z})] = solid ? solid_mark : uint8{0};
                }
            }
        }
    }

    auto flood() -> void {
        const std::size_t wide  = static_cast<std::size_t>(size_.x);
        const std::size_t deep  = static_cast<std::size_t>(size_.z);
        const std::size_t layer = wide * deep;
        const std::size_t count = cells_.size();
        uint8* cells            = cells_.data();
        std::vector<uint32> wave;
        for (std::size_t column = 0; column < layer; ++column) {
            for (std::size_t at = column + (layer * (static_cast<std::size_t>(size_.y) - 1));
                 cells[at] != solid_mark;
                 at -= layer) {
                cells[at] = full;
                wave.push_back(static_cast<uint32>(at));
                if (at < layer) {
                    break;
                }
            }
        }
        std::vector<uint32> grown;
        for (uint8 level = full; level > sky_falloff; --level) {
            const auto next = static_cast<uint8>(level - sky_falloff);
            grown.clear();
            const auto reach = [&](std::size_t to) {
                if (cells[to] < next) {
                    cells[to] = next;
                    grown.push_back(static_cast<uint32>(to));
                }
            };
            for (const uint32 from : wave) {
                const std::size_t at = from;
                const std::size_t x  = at % wide;
                const std::size_t z  = (at / wide) % deep;
                if (x > 0) {
                    reach(at - 1);
                }
                if (x + 1 < wide) {
                    reach(at + 1);
                }
                if (z > 0) {
                    reach(at - wide);
                }
                if (z + 1 < deep) {
                    reach(at + wide);
                }
                if (at >= layer) {
                    reach(at - layer);
                }
                if (at + layer < count) {
                    reach(at + layer);
                }
            }
            std::swap(wave, grown);
        }
    }

    [[nodiscard]] auto solid_at(
        vec3i cell
    ) const -> bool {
        return cells_[at_(cell)] == solid_mark;
    }

    [[nodiscard]] auto mismatches(
        vec3i chunk_coord, const light_field& field
    ) const -> int32 {
        const vec3i base   = (chunk_coord * side) - low_;
        const uint8* cells = cells_.data();
        int32 wrong        = 0;
        for (int32 y = 0; y < side; ++y) {
            for (int32 z = 0; z < side; ++z) {
                const uint8* row = cells + at_(base + vec3i{0, y, z});
                for (int32 x = 0; x < side; ++x) {
                    const uint8 cell = row[x];
                    const uint8 want = cell == solid_mark ? uint8{0} : cell;
                    const uint8 got  = field.level_at(x, y, z);
                    if (want != got && wrong++ == 0) {
                        UNSCOPED_INFO(
                            "chunk "
                            << chunk_coord.x << " " << chunk_coord.y << " " << chunk_coord.z
                            << " at " << x << " " << y << " " << z << ": got " << int32{got}
                            << ", want " << int32{want}
                        );
                    }
                }
            }
        }
        return wrong;
    }

    [[nodiscard]] auto size() const -> vec3i {
        return size_;
    }

private:
    [[nodiscard]] auto at_(
        vec3i cell
    ) const -> std::size_t {
        return (((static_cast<std::size_t>(cell.y) * static_cast<std::size_t>(size_.z)) +
                 static_cast<std::size_t>(cell.z)) *
                static_cast<std::size_t>(size_.x)) +
            static_cast<std::size_t>(cell.x);
    }

    vec3i low_{};
    vec3i size_{};
    std::vector<uint8> cells_;
};

class built_area {
public:
    built_area(
        const reference_sky& shape, vec3i chunks
    )
        : chunks_{chunks} {
        for (int32 y = 0; y < chunks.y; ++y) {
            for (int32 z = 0; z < chunks.z; ++z) {
                for (int32 x = 0; x < chunks.x; ++x) {
                    auto draft = content::model_draft::create(vec3i{side}).value();
                    for (int32 v = 0; v < side * side * side; ++v) {
                        const vec3i local{v % side, v / (side * side), (v / side) % side};
                        if (shape.solid_at((vec3i{x, y, z} * side) + local)) {
                            draft.set_voxel(local, brick).value();
                        }
                    }
                    drafts_.push_back(std::move(draft));
                }
            }
        }
        for (int32 z = 0; z < chunks.z; ++z) {
            for (int32 x = 0; x < chunks.x; ++x) {
                auto tops = std::make_shared<top_map>();
                for (int32 y = 0; y < chunks.y; ++y) {
                    auto rows = std::make_unique<content::voxel_occupancy>();
                    REQUIRE(content::build_x_rows(view_({x, y, z}), *rows));
                    tops->cover(y, *rows);
                }
                tops_.push_back(std::move(tops));
            }
        }
    }

    [[nodiscard]] auto input_of(
        vec3i coord
    ) const -> sky_light_input {
        sky_light_input input{.chunk = coord};
        for (int32 dz = -1; dz <= 1; ++dz) {
            for (int32 dx = -1; dx <= 1; ++dx) {
                const vec3i at                                      = coord + vec3i{dx, 0, dz};
                input.tops[sky_light_input::column_index({dx, dz})] = inside_(at) ?
                    tops_[static_cast<std::size_t>((at.z * chunks_.x) + at.x)] :
                    shut_tops();
                for (int32 dy = -1; dy <= 1; ++dy) {
                    const vec3i near = coord + vec3i{dx, dy, dz};
                    auto& source     = input.around[sky_light_input::chunk_index({dx, dy, dz})];
                    if (!inside_({near.x, 0, near.z}) || near.y < 0) {
                        source.solid = true;
                    } else if (near.y < chunks_.y) {
                        source.voxels = view_(near);
                    }
                }
            }
        }
        return input;
    }

private:
    [[nodiscard]] auto inside_(
        vec3i at
    ) const -> bool {
        return at.x >= 0 && at.z >= 0 && at.x < chunks_.x && at.z < chunks_.z;
    }

    [[nodiscard]] auto view_(
        vec3i at
    ) const -> content::model_view {
        return drafts_[static_cast<std::size_t>((((at.y * chunks_.z) + at.z) * chunks_.x) + at.x)]
            .read();
    }

    vec3i chunks_{};
    std::vector<content::model_draft> drafts_;
    std::vector<content::top_map_ptr> tops_;
};

auto random_buildings(
    reference_sky& shape, uint32 seed
) -> void {
    std::mt19937 random{seed};
    const vec3i size = shape.size();
    const auto below = [&](int32 limit) {
        return static_cast<int32>(random() % static_cast<uint32>(limit));
    };
    shape.fill({0, 0, 0}, {size.x, size.y / 3, size.z}, true);
    for (int32 hill = 0; hill < 12; ++hill) {
        const vec3i at{below(size.x), size.y / 3, below(size.z)};
        const vec3i wide{below(60) + 4, below(30), below(60) + 4};
        shape.fill(at, at + wide, true);
    }
    for (int32 roof = 0; roof < 8; ++roof) {
        const vec3i at{below(size.x), (size.y / 3) + 20 + below(size.y / 3), below(size.z)};
        shape.fill(at, at + vec3i{below(120) + 10, below(4), below(120) + 10}, true);
    }
    for (int32 room = 0; room < 24; ++room) {
        const vec3i at{below(size.x), below(size.y / 2), below(size.z)};
        shape.fill(at, at + vec3i{below(50) + 2, below(16) + 2, below(50) + 2}, false);
    }
    for (int32 shaft = 0; shaft < 10; ++shaft) {
        const vec3i at{below(size.x), below(size.y / 3), below(size.z)};
        shape.fill(at, {at.x + below(6), size.y - 1, at.z + below(6)}, false);
    }
}

class flat_decks final : public tile_builder {
public:
    static constexpr int32 floor_level = -6;

    auto build_column(
        terrain_context& ctx
    ) const -> void override {
        for (int32 level = floor_level; level <= 0; ++level) {
            auto draft     = content::model_draft::create(vec3i{side}).value();
            const auto put = [&](vec3i low, vec3i high) {
                for (int32 y = low.y; y <= high.y; ++y) {
                    for (int32 z = low.z; z <= high.z; ++z) {
                        for (int32 x = low.x; x <= high.x; ++x) {
                            draft.set_voxel({x, y, z}, brick).value();
                        }
                    }
                }
            };
            if (level == 0) {
                put({0, 0, 0}, {side - 1, 3, side - 1});
            } else if (level == floor_level) {
                put({0, 0, 0}, {side - 1, 20, side - 1});
            } else {
                put({30, 0, 30}, {33, side - 1, 33});
            }
            ctx.chunks.push_back({.coord = {ctx.cx, level, ctx.cz}, .voxels = std::move(draft)});
        }
    }
};

class lit_world {
public:
    lit_world(
        std::shared_ptr<content::world_store> store,
        std::unique_ptr<tile_builder> generator,
        task_executor& jobs,
        int32 level,
        int32 far_tiles = 1
    )
        : store_{std::move(store)} {
        auto& gs = world_.system<world_grid_system>();
        gs.set_grid(std::make_unique<world_grid>(world_, grid_units));
        gs.set_generator(
            std::make_unique<generation_queue>(store_, std::move(generator), jobs, grid_units)
        );
        gs.set_saver(std::make_unique<checkpoint_writer>(store_, jobs));
        viewer_ =
            world_.create().with<transform_component>().with<world_view_component>().get_entity();
        world_.edit<world_view_component>(viewer_).shells = {
            .near      = {.radius = 1, .half_height = 1},
            .visible   = {.radius = 1, .half_height = 1},
            .far_tiles = far_tiles,
        };
        look_from(level);
    }

    ~lit_world() {
        world_.system<world_grid_system>().shutdown();
    }

    lit_world(const lit_world&)                    = delete;
    auto operator=(const lit_world&) -> lit_world& = delete;

    auto look_from(
        int32 level
    ) -> void {
        turn_to(level);
        settle();
    }

    auto turn_to(
        int32 level
    ) -> void {
        level_ = level;
        world_.edit<transform_component>(viewer_).set_position(
            vec3f{1.0F, (static_cast<float32>(level) + 0.5F) * side * grid_units, 1.0F}
        );
        world_.registry().request_change<world_view_component>(viewer_);
    }

    auto settle() -> void {
        auto& gs            = world_.system<world_grid_system>();
        const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds{60};
        int32 calm          = 0;
        while (calm < 4 && std::chrono::steady_clock::now() < deadline) {
            world_.update(0.016F);
            const bool waiting = !gs.streaming_settled() || !gs.light_settled();
            calm               = waiting ? 0 : calm + 1;
            if (waiting) {
                std::this_thread::sleep_for(std::chrono::microseconds{200});
            }
        }
        REQUIRE(calm >= 4);
    }

    [[nodiscard]] auto grid() -> world_grid& {
        return *world_.system<world_grid_system>().grid();
    }

    [[nodiscard]] auto light_ms() -> float32 {
        return world_.system<world_grid_system>().get_stats().light_ms;
    }

    [[nodiscard]] auto light_settled() -> bool {
        return world_.system<world_grid_system>().light_settled();
    }

    auto step(
        uint32 budget
    ) -> uint32 {
        world_.update(0.016F);
        const uint32 relit = world_.system<world_grid_system>().get_stats().light_relit;
        CHECK(relit <= budget);
        return relit;
    }

    [[nodiscard]] auto settings() -> light_settings& {
        return world_.system<world_grid_system>().get_light_settings();
    }

    [[nodiscard]] auto light_stats() -> sky_light_stats {
        return world_.system<world_grid_system>().get_light_stats();
    }

    auto require_reference(
        std::string_view stage, int32 lowest, int32 highest
    ) -> int32 {
        INFO(stage);
        settle();
        world_.system<world_grid_system>().save_all();
        reference_sky truth{
            {.low = {-1, level_ - 1, -1}, .high = {1, highest, 1}}, light_range_max
        };
        for (int32 z = -2; z <= 2; ++z) {
            for (int32 x = -2; x <= 2; ++x) {
                const auto column = store_->load_column({x, z});
                REQUIRE(column);
                REQUIRE(*column);
                for (int32 y = lowest; y <= content::world_chunk_max_y; ++y) {
                    const auto held = decode_stored_chunk(**column, {x, y, z}, grid_units);
                    REQUIRE(held);
                    if (*held) {
                        REQUIRE(y <= highest);
                        truth.put({x, y, z}, (*held)->voxels.read());
                    }
                }
            }
        }
        truth.flood();
        int32 mixed = 0;
        int32 wrong = 0;
        for (int32 y = level_ - 1; y <= level_ + 1; ++y) {
            for (int32 z = -1; z <= 1; ++z) {
                for (int32 x = -1; x <= 1; ++x) {
                    const vec3i coord{x, y, z};
                    const auto* field = grid().sky_of(coord);
                    const light_field absent{grid().absent_sky(coord)};
                    wrong += truth.mismatches(coord, field != nullptr ? *field : absent);
                    mixed += field != nullptr && !field->is_uniform() ? 1 : 0;
                }
            }
        }
        CHECK(wrong == 0);
        return mixed;
    }

private:
    std::shared_ptr<content::world_store> store_;
    world world_;
    entity viewer_;
    int32 level_ = 0;
};

auto rolling_ground() -> std::unique_ptr<tile_builder> {
    return testing::prepared_builder(testing::prepared_terrain::rolling);
}

auto rolling_store(
    const testing::scratch_directory& scratch
) -> std::shared_ptr<content::world_store> {
    auto store =
        testing::open_prepared_world(testing::prepared_terrain::rolling, scratch.path() / "world");
    INFO((store ? std::string{} : store.error()));
    REQUIRE(store);
    return *store;
}

}  // namespace

TEST_CASE(
    "sky light of every chunk is byte for byte the flood of the whole area", "[sky_light]"
) {
    constexpr vec3i chunks{4, 3, 4};
    auto scratch = std::make_unique<sky_light_scratch>();
    int32 mixed  = 0;
    for (const uint32 seed : {1U, 2U, 3U}) {
        INFO("seed " << seed);
        reference_sky truth{{.low = {0, 0, 0}, .high = chunks - vec3i{1}}};
        random_buildings(truth, seed);
        const built_area area{truth, chunks};
        truth.flood();
        for (int32 y = 0; y < chunks.y; ++y) {
            for (int32 z = 0; z < chunks.z; ++z) {
                for (int32 x = 0; x < chunks.x; ++x) {
                    const auto field = build_sky_light(area.input_of({x, y, z}), *scratch);
                    REQUIRE(truth.mismatches({x, y, z}, field) == 0);
                    mixed += field.is_uniform() ? 0 : 1;
                }
            }
        }
    }
    CHECK(mixed > 40);
}

TEST_CASE(
    "a chunk above every top or deep below them needs no flood", "[sky_light]"
) {
    std::array<content::top_map_ptr, 9> tops;
    tops.fill(std::make_shared<const top_map>(100));
    CHECK(uniform_sky(tops, 2) == full);
    CHECK_FALSE(uniform_sky(tops, 1));
    CHECK(uniform_sky(tops, 0) == uint8{0});
    auto holed = std::make_shared<top_map>(100);
    holed->set(63, 0, 70);
    holed->settle();
    tops[0] = holed;
    CHECK_FALSE(uniform_sky(tops, 0));
    CHECK(uniform_sky(tops, -1) == uint8{0});
    CHECK(uniform_sky(tops, 2) == full);
}

TEST_CASE(
    "a streamed world across a tile seam keeps the reference light through edits and reopening",
    "[sky_light][world][grid]"
) {
    task_executor jobs;
    const testing::scratch_directory scratch{"sky-light"};
    const auto store = rolling_store(scratch);
    int32 level      = 0;
    {
        lit_world probe{store, rolling_ground(), jobs, 0};
        const auto surface = probe.grid().get_surface_voxel_y(0, 0);
        REQUIRE(surface);
        level = *surface >> 6;
    }
    {
        lit_world live{store, rolling_ground(), jobs, level};
        auto& grid          = live.grid();
        const int32 surface = *grid.get_surface_voxel_y(0, 0);
        const int32 lowest  = level - 2;
        const int32 highest = level + 2;
        live.require_reference("generated", lowest, highest);

        REQUIRE(grid.fill_voxels({-60, surface + 30, -50}, {50, surface + 31, 45}, brick) > 0);
        CHECK(live.require_reference("roof", lowest, highest) > 4);

        REQUIRE(grid.fill_voxels({-2, surface + 30, 3}, {1, surface + 31, 6}, voxel{}) > 0);
        live.require_reference("broken roof", lowest, highest);

        REQUIRE(grid.fill_voxels({-1, surface - 50, 4}, {2, surface + 1, 7}, voxel{}) > 0);
        REQUIRE(grid.fill_voxels({-40, surface - 50, 4}, {-1, surface - 46, 7}, voxel{}) > 0);
        live.require_reference("shaft and tunnel", lowest, highest);

        grid.set_voxel(vec3i{0, surface + 31, 4} * grid_units, brick);
        grid.set_voxel(vec3i{-20, surface - 48, 5} * grid_units, brick);
        live.require_reference("single voxels", lowest, highest);
    }
    lit_world reopened{store, nullptr, jobs, level};
    CHECK(reopened.require_reference("reopened", level - 2, level + 2) > 4);
}

TEST_CASE(
    "a wave of light after small edits keeps to its budget and ends at the reference",
    "[sky_light][world][grid]"
) {
    task_executor jobs;
    const testing::scratch_directory scratch{"sky-light"};
    const auto store = rolling_store(scratch);
    int32 level      = 0;
    {
        lit_world probe{store, rolling_ground(), jobs, 0};
        level = *probe.grid().get_surface_voxel_y(20, 20) >> 6;
    }
    lit_world live{store, nullptr, jobs, level};
    auto& grid          = live.grid();
    const int32 surface = *grid.get_surface_voxel_y(20, 20);
    const int32 lid     = surface + 8;
    REQUIRE(grid.fill_voxels({2, lid, 2}, {60, lid, 60}, brick) > 0);
    REQUIRE(grid.fill_voxels({18, surface - 20, 18}, {40, surface, 40}, voxel{}) > 0);
    live.require_reference("room under a lid", level - 2, level + 2);

    const uint64 built = live.light_stats().built;
    std::mt19937 random{7};
    const auto within = [&](int32 low, int32 high) {
        return low + static_cast<int32>(random() % static_cast<uint32>(high - low + 1));
    };
    uint64 waves = 0;
    for (const uint32 budget : {50U, 700U, 16384U}) {
        live.settings().voxels_per_tick = budget;
        for (int32 round = 0; round < 2; ++round) {
            for (int32 edit = 0; edit < 6; ++edit) {
                const bool roof = within(0, 1) == 0;
                const vec3i cell{
                    within(19, 39), roof ? lid : within(surface - 20, surface + 3), within(19, 39)
                };
                const bool solid = !grid.get_color(cell * grid_units).is_empty();
                grid.set_voxel(cell * grid_units, solid ? voxel{} : brick);
                waves += live.step(budget);
            }
            live.require_reference("wave", level - 2, level + 2);
        }
    }
    CHECK(waves > 1000);
    CHECK(live.light_stats().built == built);
}

TEST_CASE(
    "placing a high suspended layer relights the affected chunks in the background",
    "[sky_light][world][grid][world_edit]"
) {
    task_executor jobs;
    const testing::scratch_directory scratch{"sky-layer"};
    lit_world live{rolling_store(scratch), rolling_ground(), jobs, 0};
    auto& grid      = live.grid();
    const auto tops = grid.tops_of({0, 0});
    REQUIRE(tops);
    const int32 lid   = tops->high() + 48;
    const int32 level = lid >> 6;
    live.look_from(level);
    const auto built = live.light_stats().built;
    const auto fill  = [&](voxel value) {
        auto edit = grid.begin_edit();
        REQUIRE(edit);
        REQUIRE(edit->fill_voxels({16, lid, 16}, {47, lid, 47}, value) == 1024);
        REQUIRE(edit->commit());
    };
    fill(brick);
    CHECK(live.step(live.settings().voxels_per_tick) == 0);
    live.require_reference("suspended", level - 2, level + 2);
    CHECK(live.light_stats().built > built);
    fill({});
    CHECK(live.step(live.settings().voxels_per_tick) == 0);
    live.require_reference("removed", level - 2, level + 2);
}

TEST_CASE(
    "a thousand columns falling through a chunk seam share a budgeted sky wave",
    "[sky_light][world][grid][world_edit]"
) {
    task_executor jobs;
    const testing::scratch_directory scratch{"sky-batch"};
    lit_world live{rolling_store(scratch), rolling_ground(), jobs, 0};
    auto& grid       = live.grid();
    const auto left  = grid.tops_of({-1, 0});
    const auto right = grid.tops_of({0, 0});
    REQUIRE(left);
    REQUIRE(right);
    const int32 level = (std::max(left->high(), right->high()) + 4) >> 6;
    live.look_from(level);
    const int32 lid = (level + 1) * side;
    auto place      = grid.begin_edit();
    REQUIRE(place);
    REQUIRE(place->fill_voxels({-20, lid, 20}, {19, lid, 44}, brick));
    const auto placed = place->commit();
    REQUIRE(placed);
    REQUIRE(placed->voxels == 1000);
    live.settle();
    const uint64 built = live.light_stats().built;
    const auto tops    = grid.tops_of({0, 0});
    REQUIRE(tops);
    REQUIRE(tops->at(0, 20) == lid);

    auto edit = grid.begin_edit();
    REQUIRE(edit);
    REQUIRE(edit->fill_voxels({-20, lid, 20}, {19, lid, 44}, voxel{}));
    REQUIRE(edit->fill_voxels({-20, lid - 1, 20}, {19, lid - 1, 44}, brick));
    const auto committed = edit->commit();
    REQUIRE(committed);
    REQUIRE(committed->voxels == 2000);
    live.settings().voxels_per_tick = 200;
    REQUIRE(live.step(200) == 200);
    CHECK_FALSE(live.light_settled());
    CHECK(tops->at(0, 20) == lid);
    for (const int32 x : {-1, 0}) {
        const auto now = grid.tops_of({x, 0});
        REQUIRE(now);
        CHECK(now->at(x & 63, 20) == lid - 1);
    }

    live.settings().voxels_per_tick = 16384;
    live.require_reference("fall", -3, std::max(4, level + 1));
    CHECK(live.light_stats().built == built);
    grid.set_voxel(vec3i{0, lid - 1, 20} * grid_units, color_ids::gray[4]);
    CHECK(live.step(16384) == 0);
    CHECK(live.light_settled());
    CHECK(live.light_stats().built == built);
}

TEST_CASE(
    "sky rebuilds lost edits when only the edit cursor has expired",
    "[sky_light][world][grid][world_edit]"
) {
    task_executor jobs;
    const testing::scratch_directory scratch{"sky-stale"};
    lit_world live{rolling_store(scratch), rolling_ground(), jobs, 0};
    auto& grid      = live.grid();
    const auto tops = grid.tops_of({0, 0});
    REQUIRE(tops);
    const int32 lid = tops->at(20, 20) + 4;
    live.look_from(lid >> 6);
    const auto first     = grid.edit_serial();
    const auto occupancy = grid.occupancy_serial();
    const vec3i at       = vec3i{20, lid, 20} * grid_units;
    grid.set_voxel(at, brick);
    for (uint32 i = 0; i < 600 && grid.edits_since(first); ++i) {
        grid.set_state(at, voxel_state{static_cast<uint8>(1 + (i & 1))});
    }
    REQUIRE_FALSE(grid.edits_since(first));
    REQUIRE(grid.occupancy_changes_since(occupancy));
    live.require_reference("expired cursor", -3, 4);
    const auto now = grid.tops_of({0, 0});
    REQUIRE(now);
    CHECK(now->at(20, 20) == lid);
}

TEST_CASE(
    "edits made while chunks stream in still end at the reference light", "[sky_light][world][grid]"
) {
    task_executor jobs;
    const testing::scratch_directory scratch{"sky-light"};
    const auto store = rolling_store(scratch);
    int32 level      = 0;
    int32 surface    = 0;
    {
        lit_world probe{store, rolling_ground(), jobs, 0};
        surface = *probe.grid().get_surface_voxel_y(20, 20);
        level   = surface >> 6;
    }
    lit_world live{store, nullptr, jobs, level};
    live.settings().voxels_per_tick = 300;
    auto& grid                      = live.grid();
    const int32 lid                 = surface + 8;
    std::mt19937 random{11};
    const auto within = [&](int32 low, int32 high) {
        return low + static_cast<int32>(random() % static_cast<uint32>(high - low + 1));
    };
    uint64 waves = 0;
    for (int32 round = 0; round < 2; ++round) {
        uint32 lit_waves = 0;
        for (int32 edit = 0; edit < 6; ++edit) {
            const vec3i cell{within(19, 39), lid, within(19, 39)};
            const bool solid = !grid.get_color(cell * grid_units).is_empty();
            grid.set_voxel(cell * grid_units, solid ? voxel{} : brick);
            lit_waves += live.step(300);
        }
        CHECK(lit_waves > 0);
        waves += lit_waves;
        for (const int32 away : {2, 0}) {
            live.turn_to(level + (round % 2 == 0 ? away : -away));
            for (int32 frame = 0; frame < 40; ++frame) {
                if (frame % 13 == 0) {
                    const vec3i low{within(-50, 40), lid, within(-50, 40)};
                    static_cast<void>(grid.fill_voxels(low, low + vec3i{9, 0, 9}, brick));
                }
                if (frame % 3 == 0) {
                    const vec3i cell{
                        within(-50, 50),
                        within(0, 1) == 0 ? lid : within(surface - 9, surface),
                        within(-50, 50)
                    };
                    const bool solid = !grid.get_color(cell * grid_units).is_empty();
                    grid.set_voxel(cell * grid_units, solid ? voxel{} : brick);
                }
                std::this_thread::sleep_for(std::chrono::milliseconds{1});
                waves += live.step(300);
            }
        }
        live.require_reference("round", level - 3, level + 3);
    }
    CHECK(waves > 0);
}

TEST_CASE(
    "a wave and a background rebuild of the same chunks do not overwrite each other",
    "[sky_light][world][grid]"
) {
    task_executor jobs;
    const testing::scratch_directory scratch{"sky-light"};
    const auto store = rolling_store(scratch);
    int32 surface    = 0;
    {
        lit_world probe{store, rolling_ground(), jobs, 0};
        surface = *probe.grid().get_surface_voxel_y(20, 20);
    }
    const int32 level = surface >> 6;
    lit_world live{store, nullptr, jobs, level};
    auto& grid          = live.grid();
    const int32 floor   = (level * side) + 20;
    const int32 lid     = floor + 12;
    const auto far_wall = [&](bool solid) {
        const voxel put = solid ? brick : voxel{};
        REQUIRE(grid.fill_voxels({3, floor + 1, 3}, {12, floor + 6, 12}, put) > 0);
        const vec3i at{0, level, 0};
        const auto* placed = grid.find_chunk(at);
        REQUIRE(placed);
        REQUIRE(grid.place_chunk(at, placed->get_volume()) != nullptr);
    };
    REQUIRE(grid.fill_voxels({-10, floor + 1, -10}, {100, (level * side) + 63, 60}, voxel{}) > 0);
    static_cast<void>(grid.fill_voxels({-10, lid, -10}, {100, lid, 60}, brick));
    live.require_reference("hall", level - 2, level + 2);

    SECTION("a rebuild finishes while the wave is still crossing the seam") {
        for (int32 round = 0; round < 2; ++round) {
            live.settings().voxels_per_tick = 20;
            grid.set_voxel(vec3i{60, lid, 30} * grid_units, round % 2 == 0 ? voxel{} : brick);
            CHECK(live.step(20) == 20);
            far_wall(round % 2 == 0);
            for (int32 frame = 0; frame < 10; ++frame) {
                CHECK(live.step(20) == 20);
                std::this_thread::sleep_for(std::chrono::milliseconds{2});
            }
            live.settings().voxels_per_tick = 16384;
            live.require_reference("seam", level - 2, level + 2);
        }
    }
    SECTION("an edit lands while a rebuild of its chunk is in flight") {
        for (int32 round = 0; round < 2; ++round) {
            far_wall(round % 2 == 0);
            static_cast<void>(live.step(16384));
            grid.set_voxel(vec3i{30, lid, 30} * grid_units, round % 2 == 0 ? voxel{} : brick);
            live.require_reference("in flight", level - 2, level + 2);
        }
    }
}

TEST_CASE(
    "the surface of a column is right whatever chunk is placed first", "[sky_light][world][grid]"
) {
    world w;
    world_grid grid{w, 1};
    grid.set_tile_directory({0, 0}, content::tile_directory{});
    REQUIRE(grid.ensure_chunk({0, -1, 0}) != nullptr);
    grid.set_voxel({5, -4, 5}, brick);
    grid.set_voxel({6, -4, 6}, brick);
    REQUIRE(grid.get_surface_voxel_y(5, 5) == -4);

    content::tile_directory directory;
    auto& column = directory.column_of(*content::chunk_slot({0, 0, 0}));
    column.set_data(0);
    column.set_data(-1);
    grid.set_tile_directory({0, 0}, directory);
    CHECK_FALSE(grid.get_surface_voxel_y(5, 5));

    auto tops = std::make_shared<top_map>();
    tops->set(5, 5, 44);
    tops->set(6, 6, -4);
    tops->settle();
    grid.set_tops({0, 0}, tops);
    CHECK(grid.get_surface_voxel_y(5, 5) == 44);
    CHECK(grid.get_surface_voxel_y(6, 6) == -4);
    CHECK_FALSE(grid.get_surface_voxel_y(7, 7));
}

TEST_CASE(
    "a roof opened over chunks that are not loaded lights them when they arrive",
    "[sky_light][world][grid]"
) {
    task_executor jobs;
    const auto store    = content::world_store::in_memory({}, {});
    const int32 lowest  = flat_decks::floor_level - 1;
    constexpr int32 top = 2;
    lit_world live{store, std::make_unique<flat_decks>(), jobs, 0, 0};
    REQUIRE(live.grid().fill_voxels({-6, 0, -4}, {5, 3, 8}, voxel{}) > 0);
    live.require_reference("opened", lowest, top);
    const auto tops = live.grid().tops_of({0, 0});
    REQUIRE(tops);
    REQUIRE(tops->unresolved().any());

    live.look_from(-3);
    CHECK(live.require_reference("half way down", lowest, top) > 0);
    live.look_from(flat_decks::floor_level + 1);
    CHECK(live.require_reference("at the bottom", lowest, top) > 0);
    const auto found = live.grid().tops_of({0, 0});
    REQUIRE(found);
    CHECK_FALSE(found->unresolved().any());
    CHECK(found->at(0, 0) == (flat_decks::floor_level * side) + 20);
}

TEST_CASE(
    "sky light holds stationary voxels and column tops until collection", "[world][sky]"
) {
    task_executor jobs;
    sky_light_builder builder{jobs};
    sky_light_input input;
    input.tops.fill(open_tops());
    auto tops                                  = std::make_shared<top_map>();
    input.tops[sky_light_input::middle_column] = tops;
    auto draft =
        std::make_shared<content::model_draft>(content::model_draft::create(vec3i{side}).value());
    auto& source      = input.around[sky_light_input::middle_chunk];
    source.stationary = draft;
    source.voxels     = draft->read();
    REQUIRE(builder.request(std::move(input), {}));
    builder.wait_idle();
    CHECK(builder.pending_count() == 1);
    CHECK(draft.use_count() > 1);
    CHECK(tops.use_count() > 1);
    REQUIRE(builder.try_pop());
    CHECK(builder.pending_count() == 0);
    CHECK(draft.use_count() == 1);
    CHECK(tops.use_count() == 1);
}

TEST_CASE(
    "sky light cost on real terrain", "[.light_measure]"
) {
    task_executor jobs;
    const testing::scratch_directory scratch{"sky-light"};
    lit_world live{rolling_store(scratch), rolling_ground(), jobs, 0};
    const int32 mixed = live.require_reference("measured", -3, 4);
    auto& grid        = live.grid();
    const int32 lid   = *grid.get_surface_voxel_y(20, 20) + 8;
    REQUIRE(grid.fill_voxels({2, lid, 2}, {60, lid, 60}, brick) > 0);
    live.settle();
    float32 worst     = 0.0F;
    float64 spent     = 0.0;
    uint64 relit      = 0;
    int32 ticks       = 0;
    const int32 edits = 40;
    for (int32 edit = 0; edit < edits; ++edit) {
        grid.set_voxel(vec3i{30, lid, 30} * grid_units, edit % 2 == 0 ? voxel{} : brick);
        do {
            relit += live.step(live.settings().voxels_per_tick);
            worst = std::max(worst, live.light_ms());
            spent += static_cast<float64>(live.light_ms());
            ++ticks;
        } while (!live.light_settled());
    }
    const auto stats = live.light_stats();
    WARN(
        stats.built
        << " chunks built, " << mixed << " mixed in view, "
        << (stats.work_ms / static_cast<float64>(std::max<uint64>(stats.built, 1))) << " ms mean, "
        << stats.max_ms << " ms max; one lid voxel: " << (relit / edits) << " voxels, "
        << (static_cast<float64>(ticks) / edits) << " ticks, " << (spent / edits)
        << " ms, worst tick " << worst << " ms"
    );
}
