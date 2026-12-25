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

constexpr int32 units = default_world_units_per_voxel;

struct counter_component {
    int32 value = 0;
};

auto shallow() -> std::unique_ptr<tile_builder> {
    return testing::prepared_builder(testing::prepared_terrain::shallow);
}

auto register_counter(
    world_grid_system& gs
) -> void {
    gs.fixture_kinds().add("test.counter", [](world& w, const fixture_spawn& spawn) {
        const auto made =
            w.create().with<transform_component>().with<counter_component>().get_entity();
        const auto unit = static_cast<float32>(spawn.world_units_per_voxel);
        w.edit<transform_component>(made).set_position(
            {static_cast<float32>(spawn.cell.x) * unit,
             static_cast<float32>(spawn.cell.y) * unit,
             static_cast<float32>(spawn.cell.z) * unit}
        );
        return made;
    });
    gs.fixture_codecs().register_for<counter_component>(
        "counter",
        1,
        [](const counter_component& held) {
            const auto bits = std::bit_cast<std::array<uint8, 4>>(held.value);
            return std::vector<uint8>{bits.begin(), bits.end()};
        },
        [](std::span<const uint8> bytes, uint16 version, counter_component& held) {
            if (version != 1 || bytes.size() != 4) {
                return false;
            }
            std::array<uint8, 4> bits{};
            std::ranges::copy(bytes, bits.begin());
            held.value = std::bit_cast<int32>(bits);
            return true;
        }
    );
}

class corner_fixtures final : public tile_builder {
public:
    explicit corner_fixtures(
        std::unique_ptr<tile_builder> ground
    )
        : ground_{std::move(ground)} {}

    auto build_column(
        terrain_context& ctx
    ) const -> void override {
        ground_->build_column(ctx);
        if (vec2i{ctx.cx, ctx.cz} != vec2i{1, 1} || ctx.chunks.empty()) {
            return;
        }
        auto& top = *std::ranges::max_element(ctx.chunks, {}, [](const auto& chunk) {
            return chunk.coord.y;
        });
        top.fixtures.push_back({
            .kind     = "test.counter",
            .cell     = {3, 63, 3},
            .rotation = 1,
            .variant  = 2,
            .blocks   = {{.tag = "counter", .version = 1, .bytes = {42, 0, 0, 0}}},
        });
    }

private:
    std::unique_ptr<tile_builder> ground_;
};

class fixture_world {
public:
    fixture_world(
        std::shared_ptr<content::world_store> store,
        std::unique_ptr<tile_builder> generator,
        task_executor& jobs,
        bool registered = true
    ) {
        auto& gs = world_.system<world_grid_system>();
        if (registered) {
            register_counter(gs);
        }
        gs.set_grid(std::make_unique<world_grid>(world_, units));
        auto tiles = std::make_unique<generation_queue>(store, std::move(generator), jobs, units);
        gs.set_generator(std::move(tiles));
        auto saver = std::make_unique<checkpoint_writer>(store, jobs);
        saver->set_interval(0.25F);
        gs.set_saver(std::move(saver));
        viewer_ =
            world_.create().with<transform_component>().with<world_view_component>().get_entity();
        world_.edit<world_view_component>(viewer_).shells = view_;
        settle();
    }

    ~fixture_world() {
        world_.system<world_grid_system>().shutdown();
    }

    fixture_world(const fixture_world&)                    = delete;
    auto operator=(const fixture_world&) -> fixture_world& = delete;

    auto settle() -> void {
        auto& gs            = world_.system<world_grid_system>();
        const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds{120};
        int32 calm          = 0;
        while (calm < 12 && std::chrono::steady_clock::now() < deadline) {
            world_.update(0.016F);
            const bool waiting = !gs.streaming_settled() || !gs.light_settled();
            calm               = waiting ? 0 : calm + 1;
            if (waiting && gs.status().tiles_pending > 0) {
                gs.generator()->wait_idle();
            }
        }
        REQUIRE(calm >= 12);
    }

    auto look_away() -> void {
        world_.registry().remove<world_view_component>(viewer_);
        settle();
    }

    auto move_to_column(
        vec2i column
    ) -> void {
        if (!world_.registry().has<world_view_component>(viewer_)) {
            world_.registry().add(viewer_, world_view_component{.shells = view_});
        }
        const auto span = static_cast<float32>(chunk::size * units);
        world_.edit<transform_component>(viewer_).set_position(
            {(static_cast<float32>(column.x) + 0.5F) * span,
             0.0F,
             (static_cast<float32>(column.y) + 0.5F) * span}
        );
        world_.registry().request_change<world_view_component>(viewer_);
        settle();
    }

    [[nodiscard]] auto counters() -> std::vector<std::pair<entity, int32>> {
        std::vector<std::pair<entity, int32>> found;
        world_.registry().for_each<counter_component>(
            [&](entity ent, const counter_component& held) { found.emplace_back(ent, held.value); }
        );
        return found;
    }

    [[nodiscard]] auto system() -> world_grid_system& {
        return world_.system<world_grid_system>();
    }

    [[nodiscard]] auto ecs() -> world& {
        return world_;
    }

private:
    static constexpr residency_shells view_{
        .near      = {.radius = 1, .half_height = 1},
        .visible   = {.radius = 1, .half_height = 50},
        .far_tiles = 1,
    };

    world world_;
    entity viewer_;
};

auto disk_store(
    const std::filesystem::path& root, bool create
) -> std::shared_ptr<content::world_store> {
    if (create) {
        auto store = testing::open_prepared_world(testing::prepared_terrain::shallow, root);
        INFO((store ? std::string{} : store.error()));
        REQUIRE(store);
        return *store;
    }
    auto store =
        content::world_store::open_on_disk(root, content::catalog_versions::engine_defaults());
    REQUIRE(store);
    return *store;
}

}  // namespace

TEST_CASE(
    "a placed fixture keeps its state across unloading and restarting", "[storage][fixtures]"
) {
    const testing::scratch_directory scratch{"stored-fixtures"};
    const auto root = scratch.path() / "world";
    task_executor jobs;
    {
        fixture_world session{disk_store(root, true), shallow(), jobs};
        auto& gs     = session.system();
        const auto y = gs.grid()->get_surface_voxel_y(5, 5);
        REQUIRE(y);
        const auto placed =
            gs.place_fixture({.kind = "test.counter", .rotation = 2}, {5, *y + 1, 5});
        REQUIRE(placed);
        session.ecs().edit<counter_component>(*placed).value = 7;
        REQUIRE(gs.stored_fixture_count() == 1);

        session.look_away();
        REQUIRE(session.counters().empty());
        session.move_to_column({0, 0});
        const auto back = session.counters();
        REQUIRE(back.size() == 1);
        REQUIRE(back.front().second == 7);
        const auto& stored = session.ecs().get<stored_fixture_component>(back.front().first);
        REQUIRE(stored.record.rotation == 2);
        REQUIRE(stored.record.kind == "test.counter");
    }

    fixture_world offline{disk_store(root, false), nullptr, jobs};
    const auto restored = offline.counters();
    REQUIRE(restored.size() == 1);
    REQUIRE(restored.front().second == 7);

    REQUIRE(offline.system().remove_fixture(restored.front().first));
    offline.system().save_all();
}

TEST_CASE(
    "a removed fixture does not come back", "[storage][fixtures]"
) {
    const testing::scratch_directory scratch{"stored-fixtures-removed"};
    const auto root = scratch.path() / "world";
    task_executor jobs;
    {
        fixture_world session{disk_store(root, true), shallow(), jobs};
        auto& gs     = session.system();
        const auto y = gs.grid()->get_surface_voxel_y(9, 9);
        REQUIRE(y);
        const auto placed = gs.place_fixture({.kind = "test.counter"}, {9, *y + 1, 9});
        REQUIRE(placed);
        gs.save_all();
        REQUIRE(gs.remove_fixture(*placed));
    }
    fixture_world offline{disk_store(root, false), nullptr, jobs};
    REQUIRE(offline.counters().empty());
}

TEST_CASE(
    "a fixture of an unregistered kind keeps its record until the kind returns",
    "[storage][fixtures]"
) {
    const testing::scratch_directory scratch{"stored-fixtures-orphan"};
    const auto root = scratch.path() / "world";
    task_executor jobs;
    {
        fixture_world session{disk_store(root, true), shallow(), jobs};
        const auto y = session.system().grid()->get_surface_voxel_y(4, 4);
        REQUIRE(y);
        const auto placed =
            session.system().place_fixture({.kind = "test.counter"}, {4, *y + 1, 4});
        REQUIRE(placed);
        session.ecs().edit<counter_component>(*placed).value = 11;
    }
    {
        fixture_world unaware{disk_store(root, false), nullptr, jobs, false};
        REQUIRE(unaware.counters().empty());
        auto& grid       = *unaware.system().grid();
        const auto above = grid.get_surface_voxel_y(20, 20);
        REQUIRE(above);
        REQUIRE(
            grid.fill_voxels({20, *above + 1, 20}, {20, *above + 1, 20}, voxel{color_ids::white}) ==
            1
        );
        unaware.system().save_all();
    }
    fixture_world aware{disk_store(root, false), nullptr, jobs};
    const auto restored = aware.counters();
    REQUIRE(restored.size() == 1);
    REQUIRE(restored.front().second == 11);
}

TEST_CASE(
    "fixtures written by the generator appear when the tile loads", "[storage][fixtures]"
) {
    const testing::scratch_directory scratch{"stored-fixtures-generated"};
    constexpr std::array home{content::tile_coord{0, 0}};
    auto store =
        testing::open_prepared_world(testing::prepared_terrain::shallow, scratch.path() / "world", home);
    INFO((store ? std::string{} : store.error()));
    REQUIRE(store);
    task_executor jobs;
    fixture_world session{*store, std::make_unique<corner_fixtures>(shallow()), jobs};
    const auto found = session.counters();
    REQUIRE(found.size() == 1);
    REQUIRE(found.front().second == 42);
    const auto& stored = session.ecs().get<stored_fixture_component>(found.front().first);
    REQUIRE(stored.record.variant == 2);
    REQUIRE(stored.record.cell == vec3i{3, 63, 3});
}

TEST_CASE(
    "fixture state blocks without a codec survive a rewrite", "[storage][fixtures]"
) {
    fixture_state_codecs codecs;
    registry reg;
    const std::vector<content::fixture_block> previous{
        {.tag = "mod.future", .version = 3, .bytes = {1, 2, 3}},
    };
    const auto blocks = codecs.blocks_of(reg, entity{}, previous);
    REQUIRE(blocks == previous);
    REQUIRE(fixture_records_hash({}) == 0);
}

TEST_CASE(
    "a state block newer than its codec survives a rewrite", "[storage][fixtures]"
) {
    world w;
    auto& gs = w.system<world_grid_system>();
    register_counter(gs);
    const auto made                       = w.create().with<counter_component>().get_entity();
    w.edit<counter_component>(made).value = 5;
    const std::vector<content::fixture_block> previous{
        {.tag = "counter", .version = 2, .bytes = {9, 9, 9, 9, 9}},
    };
    const auto blocks = gs.fixture_codecs().blocks_of(w.registry(), made, previous);
    REQUIRE(blocks == previous);
}
