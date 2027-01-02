#include <catch2/catch_test_macros.hpp>

import std;
import vw.core;
import vw.world;
import vw.world.content;
import vw.testbed.creative;

using namespace vw;
using namespace vw::testbed;

namespace {

auto put(
    ecs::world_grid& grid, vec3i at, voxel value = color_ids::white
) -> void {
    auto edit = grid.begin_edit();
    REQUIRE(edit);
    REQUIRE(edit->set_voxel(at, value));
    REQUIRE(edit->commit());
}

}  // namespace

TEST_CASE(
    "testbed creative starts in flight and scrolls the complete palette", "[testbed][creative]"
) {
    creative_selection selection;
    CHECK_FALSE(selection.selected());
    CHECK(selection.slot() == 0);
    CHECK(selection.brush_size() == 1);
    selection.scroll(0.25);
    CHECK_FALSE(selection.selected());
    selection.scroll(0.75);
    for (const auto& choice : voxel_menu) {
        CHECK(selection.selected() == choice.id);
        selection.scroll(1.0);
    }
    CHECK(selection.slot() == 1);
    selection.scroll(-2.0);
    CHECK(selection.slot() == static_cast<int32>(voxel_menu.size()) - 1);
    selection.select(0);
    selection.scroll(-1.0);
    CHECK(selection.selected() == voxel_menu.back().id);
    selection.scroll(3.0);
    CHECK(selection.slot() == 3);
    selection.scroll(0.5);
    selection.select(9);
    selection.scroll(0.5);
    CHECK(selection.selected() == voxel{color_ids::red[8], material_ids::lava});
    selection.select(0);
    CHECK_FALSE(selection.selected());
}

TEST_CASE(
    "testbed creative samples both color and material and keeps one custom block",
    "[testbed][creative]"
) {
    creative_selection selection;
    selection.sample(color_ids::white);
    CHECK(selection.slot() == 6);
    selection.sample(voxel{color_ids::white, material_ids::lamp});
    CHECK(selection.slot() == 13);
    const voxel custom{color_ids::white, material_ids::wood};
    selection.sample(custom);
    CHECK(selection.slot() == static_cast<int32>(voxel_menu.size()) + 1);
    CHECK(selection.selected() == custom);
    selection.scroll(1.0);
    CHECK(selection.slot() == 1);
    selection.sample(color_ids::white);
    selection.scroll(-6.0);
    CHECK(selection.selected() == custom);
    selection.sample(color_ids::black);
    selection.sample(voxel{});
    CHECK(selection.slot() == static_cast<int32>(voxel_menu.size()) + 1);
    CHECK(selection.selected() == voxel{color_ids::black});
    selection.select(0);
    selection.scroll(-1.0);
    CHECK(selection.selected() == voxel{color_ids::black});
}

TEST_CASE(
    "testbed creative places the falling material over an empty shaft", "[testbed][creative]"
) {
    ecs::world world;
    ecs::world_grid grid{world};
    grid.register_column({0, 0}, {});
    creative_selection selection;
    selection.scroll(-1.0);
    REQUIRE(selection.selected() == falling_voxel);
    REQUIRE(selection.selected()->material == material_ids::debug_fall);
    const voxel_pick hit{{1, 7, 2}, {2, 7, 2}};
    put(grid, hit.solid_voxel_pos);
    selection.set_brush_size(3);
    const auto placed = apply_brush(grid, hit, edit_action::place, selection, {1, 10, 2});
    REQUIRE(placed);
    CHECK(placed->voxels == 27);
    CHECK(grid.matter_at({3, 5, 2}).is_empty());
    CHECK(grid.matter_at({3, 6, 2}) == falling_voxel);
    selection.select(0);
    selection.sample(grid.matter_at({3, 6, 2}));
    CHECK(selection.slot() == static_cast<int32>(voxel_menu.size()));
}

TEST_CASE(
    "testbed bridge sleeps over open air until a local wake", "[testbed][creative][cells]"
) {
    ecs::world world;
    auto& host = world.system<ecs::world_grid_system>();
    host.set_grid(std::make_unique<ecs::world_grid>(world, 8));
    auto& grid = *host.grid();
    grid.register_column({0, 0}, {});
    auto& settings = world.system<ecs::cell_simulation_system>().settings();
    REQUIRE(settings.enabled);
    const auto placed = place_sleeping_bridge(world, {16, 12, 24}, true);
    REQUIRE(placed);
    CHECK(placed->voxels == 45);
    CHECK(settings.enabled);
    CHECK(settings.stagger);
    CHECK(grid.matter_at({9, 12, 23}) == falling_voxel);
    CHECK(grid.matter_at({23, 12, 25}) == falling_voxel);
    CHECK(grid.matter_at({16, 11, 24}).is_empty());
    const auto* held = grid.find_chunk({});
    REQUIRE(held);
    REQUIRE(held->activity().none());
    const auto hit = pick_voxel(grid, {132.0F, 100.0F, 68.0F}, {0.0F, 0.0F, 1.0F}, 48);
    REQUIRE(hit);
    CHECK(hit->solid_voxel_pos == vec3i{16, 12, 23});
    grid.wake_cells(hit->solid_voxel_pos - vec3i{2}, hit->solid_voxel_pos + vec3i{2});
    CHECK(held->activity().any());
    CHECK(grid.matter_at(hit->solid_voxel_pos) == falling_voxel);
}

TEST_CASE(
    "testbed bridge placement is atomic and keeps disabled simulation", "[testbed][creative][cells]"
) {
    ecs::world world;
    auto& host = world.system<ecs::world_grid_system>();
    host.set_grid(std::make_unique<ecs::world_grid>(world, 8));
    auto& grid = *host.grid();
    grid.register_column({0, 0}, {});
    auto& settings = world.system<ecs::cell_simulation_system>().settings();
    put(grid, {16, 12, 26});
    const auto cursor = grid.edit_serial();
    CHECK_FALSE(place_sleeping_bridge(world, {16, 12, 24}, false));
    CHECK_FALSE(place_sleeping_bridge(world, {16, 13, 24}, false));
    CHECK_FALSE(place_sleeping_bridge(world, {16, 12, 63}, false));
    CHECK(grid.edit_serial() == cursor);
    CHECK(settings.enabled);
    CHECK(grid.matter_at({16, 12, 26}) == voxel{color_ids::white});
    CHECK(grid.matter_at({15, 12, 17}).is_empty());
    settings.enabled = false;
    REQUIRE(place_sleeping_bridge(world, {16, 14, 24}, false));
    CHECK_FALSE(settings.enabled);
    CHECK(grid.matter_at({15, 14, 17}) == falling_voxel);
    CHECK(grid.matter_at({17, 14, 31}) == falling_voxel);
}

TEST_CASE(
    "testbed falling layers match their requested cell count", "[testbed][creative][cells]"
) {
    for (const uint32 count : {1000U, 10000U, 25000U, 50000U, 100000U}) {
        INFO("layer " << count);
        const auto size = falling_layer_size(count);
        REQUIRE(size);
        REQUIRE(size->x > 0);
        REQUIRE(size->y > 0);
        CHECK(static_cast<uint32>(size->x * size->y) == count);
    }
    CHECK(falling_layer_size(1000) == vec2i{40, 25});
    CHECK(falling_layer_size(10000) == vec2i{100, 100});
    CHECK_FALSE(falling_layer_size(0));
    CHECK_FALSE(falling_layer_size(10001));
    CHECK_FALSE(falling_layer_size(99999));
    CHECK_FALSE(falling_layer_size(std::numeric_limits<uint32>::max()));
}

TEST_CASE(
    "testbed mountain has a through hole and the arch has an open span",
    "[testbed][creative][cells]"
) {
    const auto mountain = make_falling_formation(falling_shape::mountain);
    const auto arch     = make_falling_formation(falling_shape::arch);
    REQUIRE(mountain.cells.size() == 6689);
    REQUIRE(arch.cells.size() == 3567);
    CHECK(mountain.moves_for(22) == 160735);
    CHECK(arch.moves_for(22) == 108221);
    const auto filled = [](const falling_formation& form, vec3i at) {
        return std::ranges::contains(form.cells, at, &formation_cell::offset);
    };
    for (const auto& cell : mountain.cells) {
        const auto at = cell.offset;
        if (std::abs(at.x) <= 6) {
            REQUIRE(std::abs(at.y - 10) > 3);
        }
    }
    CHECK(filled(mountain, {0, 3, 0}));
    CHECK(filled(mountain, {0, 17, 0}));
    CHECK(filled(mountain, {-10, 10, 0}));
    CHECK(filled(mountain, {10, 10, 0}));
    CHECK(filled(mountain, {-10, 27, -1}));
    CHECK(filled(mountain, {24, 4, 11}));
    CHECK_FALSE(filled(mountain, {24, 4, 0}));
    CHECK(std::ranges::count(mountain.cells, 27, [](const auto& cell) {
              return cell.offset.y;
          }) < 5);
    CHECK_FALSE(filled(arch, {0, 0, 0}));
    CHECK(filled(arch, {0, 26, 0}));
    CHECK(filled(arch, {-18, 0, 0}));
    CHECK(filled(arch, {18, 0, 0}));
    for (const auto shape : {falling_shape::mountain, falling_shape::arch}) {
        const auto form    = make_falling_formation(shape);
        const auto rotated = make_falling_formation(shape, false);
        CHECK(std::ranges::equal(form.cells, rotated.cells, [&](const auto& a, const auto& b) {
            return form.bounds.contains(a.offset) && rotated.bounds.contains(b.offset) &&
                b.offset == vec3i{a.offset.z, a.offset.y, a.offset.x} &&
                a.value.material == material_ids::debug_fall && a.value == b.value &&
                a.resting_y == b.resting_y;
        }));
    }
}

TEST_CASE(
    "testbed refuses a blocked formation before writing any grains", "[testbed][creative][cells]"
) {
    ecs::world world;
    ecs::world_grid grid{world};
    grid.register_column({0, 0}, {});
    constexpr vec3i origin{32, 24, 32};
    const auto arch = make_falling_formation(falling_shape::arch);
    put(grid, origin + vec3i{22, -1, 4});
    const auto before = grid.edit_serial();
    auto edit         = grid.begin_edit();
    REQUIRE(edit);
    const auto result = arch.stage(*edit, origin);
    REQUIRE_FALSE(result);
    CHECK(result.error() == ecs::world_edit_error::occupied);
    CHECK(edit->read_matter(origin + arch.cells.front().offset) == voxel{});
    edit->abort();
    CHECK(grid.edit_serial() == before);
    CHECK(grid.matter_at(origin + vec3i{22, -1, 4}) == voxel{color_ids::white});
}

TEST_CASE(
    "testbed falling shapes wake locally, settle in column order and reset asleep",
    "[testbed][creative][cells]"
) {
    for (const auto shape : {falling_shape::mountain, falling_shape::arch}) {
        task_executor executor{2};
        ecs::world world;
        auto& host = world.system<ecs::world_grid_system>();
        host.set_grid(std::make_unique<ecs::world_grid>(world, 1));
        host.set_generator(
            std::make_unique<ecs::generation_queue>(
                content::world_store::in_memory({}, {}), nullptr, executor, 1
            )
        );
        const auto viewer =
            world.create()
                .with<ecs::transform_component>()
                .with<ecs::world_view_component>()
                .get_entity();
        world.edit<ecs::world_view_component>(viewer).shells = {
            .near      = {.radius = 1, .half_height = 1},
            .visible   = {.radius = 1, .half_height = 2},
            .far_tiles = 0
        };
        world.update(0.0F);
        auto& grid = *host.grid();
        grid.register_column({0, 0}, {});
        const auto form    = make_falling_formation(shape);
        auto& sim          = world.system<ecs::cell_simulation_system>();
        const auto& limits = sim.settings();
        REQUIRE(limits.pages_per_tick == 64);
        REQUIRE(limits.checks_per_tick == 2048);
        REQUIRE(limits.starts_per_tick == 512);
        REQUIRE(limits.moves_per_tick == 2048);
        const auto advance = [&] {
            const auto before = sim.stats();
            world.step();
            const auto& after = sim.stats();
            REQUIRE(after.pages - before.pages <= limits.pages_per_tick);
            REQUIRE(after.checks - before.checks <= limits.checks_per_tick);
            REQUIRE(after.starts - before.starts <= limits.starts_per_tick);
            REQUIRE(after.moves - before.moves <= limits.moves_per_tick);
            REQUIRE(after.late_moves == 0);
        };
        constexpr vec3i base{32, 2, 32};
        constexpr vec3i origin{32, 24, 32};
        const auto count_grains = [&] {
            const ecs::world_read_context read{grid};
            std::size_t count = 0;
            const auto low    = base + form.bounds.low;
            const auto high   = origin + form.bounds.high;
            for (int32 z = low.z; z <= high.z; ++z) {
                for (int32 x = low.x; x <= high.x; ++x) {
                    for (int32 y = low.y; y <= high.y; ++y) {
                        count +=
                            read.matter_at({x, y, z}).material == falling_voxel.material ? 1U : 0U;
                    }
                }
            }
            return count;
        };
        auto edit = grid.begin_edit();
        REQUIRE(edit);
        REQUIRE(edit->fill_voxels({8, 1, 20}, {56, 1, 44}, color_ids::gray[5]));
        REQUIRE(form.stage(*edit, origin));
        REQUIRE(commit_sleeping(world, *edit));
        REQUIRE(sim.settings().enabled);
        REQUIRE(sim.settings().stagger);
        const auto* held = grid.find_chunk({});
        REQUIRE(held);
        for (int32 tick = 0; tick < 8; ++tick) {
            advance();
        }
        REQUIRE(held->activity().none());
        CHECK(sim.stats().jobs == 0);
        CHECK(count_grains() == form.cells.size());
        const vec3f eye{shape == falling_shape::mountain ? 32.5F : 49.5F, 26.5F, 62.5F};
        const auto hit = pick_voxel(grid, eye, {0.0F, 0.0F, -1.0F}, 48);
        REQUIRE(hit);
        grid.wake_cells(hit->solid_voxel_pos - vec3i{2}, hit->solid_voxel_pos + vec3i{2});
        for (int32 tick = 0; tick < 6; ++tick) {
            advance();
        }
        CHECK(sim.stats().moves > 0);
        CHECK(sim.stats().moves < form.cells.size());
        grid.wake_cells(origin + form.bounds.low, origin + form.bounds.high);
        for (int32 tick = 0; tick < 600 && held->activity().any(); ++tick) {
            advance();
            if (tick == 40) {
                CHECK_FALSE(grid.moving_cells().empty());
                CHECK(count_grains() == form.cells.size());
            }
        }
        REQUIRE(held->activity().none());
        CHECK(grid.moving_cells().empty());
        CHECK(count_grains() == form.cells.size());
        CHECK(sim.stats().starts >= form.cells.size());
        CHECK(sim.stats().checks >= sim.stats().starts);
        CHECK(sim.stats().late_moves == 0);
        CHECK(sim.stats().moves == form.moves_for(22));
        CHECK(sim.stats().ready_pages == 0);
        CHECK(sim.stats().deferred_pages == 0);
        REQUIRE(std::ranges::all_of(form.cells, [&](const auto& cell) {
            return grid.matter_at(base + cell.resting_offset()) == cell.value;
        }));
        auto repeat = grid.begin_edit();
        REQUIRE(repeat);
        for (const auto& cell : form.cells) {
            REQUIRE(repeat->set_voxel(base + cell.resting_offset(), {}));
        }
        REQUIRE(form.stage(*repeat, origin));
        REQUIRE(commit_sleeping(world, *repeat));
        CHECK(held->activity().none());
        CHECK(std::ranges::all_of(form.cells, [&](const auto& cell) {
            return grid.matter_at(origin + cell.offset) == cell.value;
        }));
    }
}

TEST_CASE(
    "testbed creative cubes grow from every face in the requested direction", "[testbed][creative]"
) {
    const vec3i cell{-1, 0, 63};
    for (const auto face : spatial::cube::faces) {
        const auto normal = spatial::cube::normal_offset(face);
        const voxel_pick hit{cell, cell + normal};
        for (const int32 side : brush_sizes) {
            const auto placed  = brush_bounds_for(hit, edit_action::place, side);
            const auto removed = brush_bounds_for(hit, edit_action::remove, side);
            REQUIRE(placed);
            REQUIRE(removed);
            CHECK(placed->cell_count() == static_cast<std::size_t>(side * side * side));
            CHECK(removed->cell_count() == placed->cell_count());
            CHECK_FALSE(placed->contains(cell));
            CHECK_FALSE(removed->contains(cell + normal));
            CHECK(placed->contains(cell + normal));
            CHECK(removed->contains(cell));
            CHECK(placed->contains(cell + normal * side));
            CHECK(removed->contains(cell - normal * (side - 1)));
            CHECK(placed->low + placed->high == cell * 2 + normal * (side + 1));
            CHECK(removed->low + removed->high == cell * 2 - normal * (side - 1));
        }
    }
    CHECK_FALSE(brush_bounds_for({cell, cell}, edit_action::place, 1));
    const voxel_pick hit{cell, cell + vec3i{0, 1, 0}};
    CHECK_FALSE(brush_bounds_for(hit, edit_action::torch, 1));
    CHECK_FALSE(brush_bounds_for(hit, edit_action::remove, 2));
    creative_selection selection;
    selection.set_brush_size(7);
    selection.set_brush_size(9);
    selection.set_brush_size(4);
    CHECK(selection.brush_size() == 7);
}

TEST_CASE(
    "testbed creative ray uses distance in voxels and respects unknown terrain",
    "[testbed][creative]"
) {
    ecs::world world;
    ecs::world_grid grid{world, 8};
    grid.register_column({-1, 0}, {});
    grid.register_column({1, 0}, {});
    const voxel lamp{color_ids::white, material_ids::lamp};
    put(grid, {-3, 5, 5}, lamp);
    put(grid, {65, 5, 5});
    const vec3f eye{-4.0F, 44.0F, 44.0F};
    CHECK_FALSE(pick_voxel(grid, eye, {}, 2));
    CHECK_FALSE(pick_voxel(grid, eye, {-1.0F, 0.0F, 0.0F}, 1));
    const auto hit = pick_voxel(grid, eye, {-4.0F, 0.0F, 0.0F}, 2);
    REQUIRE(hit);
    CHECK(hit->solid_voxel_pos == vec3i{-3, 5, 5});
    CHECK(hit->empty_voxel_pos == vec3i{-2, 5, 5});
    creative_selection selection;
    selection.sample(grid.matter_at(hit->solid_voxel_pos));
    CHECK(selection.selected() == lamp);
    CHECK_FALSE(pick_voxel(grid, {-20.0F, 44.0F, 44.0F}, {1.0F, 0.0F, 0.0F}, 3));
    CHECK_FALSE(pick_voxel(grid, eye, {1.0F, 0.0F, 0.0F}, 66));
    grid.register_column({0, 0}, {});
    const auto across = pick_voxel(grid, eye, {1.0F, 0.0F, 0.0F}, 66);
    REQUIRE(across);
    CHECK(across->solid_voxel_pos == vec3i{65, 5, 5});
    CHECK(across->empty_voxel_pos == vec3i{64, 5, 5});
    put(grid, {3, 5, 3});
    const auto diagonal = pick_voxel(grid, {4.0F, 44.0F, 4.0F}, {1.0F, 0.0F, 1.0F}, 4);
    REQUIRE(diagonal);
    CHECK(diagonal->solid_voxel_pos == vec3i{3, 5, 3});
    CHECK(brush_bounds_for(*diagonal, edit_action::place, 1));
}

TEST_CASE(
    "testbed creative edits only vacant cells across chunks and removes inward",
    "[testbed][creative]"
) {
    ecs::world world;
    ecs::world_grid grid{world, 8};
    grid.register_column({0, 0}, {});
    grid.register_column({1, 0}, {});
    const voxel_pick hit{{63, 2, 8}, {63, 3, 8}};
    const vec3i eye{63, 9, 8};
    put(grid, hit.solid_voxel_pos);
    put(grid, {64, 4, 8}, color_ids::black);
    creative_selection selection;
    selection.select(8);
    selection.set_brush_size(3);
    const auto placed = apply_brush(grid, hit, edit_action::place, selection, eye);
    REQUIRE(placed);
    CHECK(placed->voxels == 26);
    CHECK(placed->chunks == 2);
    CHECK(grid.matter_at({64, 4, 8}) == voxel{color_ids::black});
    CHECK(grid.matter_at({64, 5, 9}) == *selection.selected());
    CHECK(grid.matter_at({62, 3, 7}) == *selection.selected());
    CHECK(grid.matter_at(hit.solid_voxel_pos) == voxel{color_ids::white});
    CHECK(grid.matter_at({62, 2, 7}).is_empty());
    const auto top = pick_voxel(grid, {508.0F, 76.0F, 68.0F}, {0.0F, -1.0F, 0.0F}, 5);
    REQUIRE(top);
    const auto removed = apply_brush(grid, *top, edit_action::remove, selection, eye);
    REQUIRE(removed);
    CHECK(removed->voxels == 27);
    CHECK(grid.matter_at({64, 4, 8}).is_empty());
    CHECK(grid.matter_at(hit.solid_voxel_pos) == voxel{color_ids::white});
    CHECK_FALSE(apply_brush(grid, *top, edit_action::place, selection, eye));
}

TEST_CASE(
    "testbed creative refuses disabled or unsafe edits without partial writes",
    "[testbed][creative]"
) {
    ecs::world world;
    ecs::world_grid grid{world, 8};
    grid.register_column({0, 0}, {});
    const voxel_pick hit{{63, 2, 8}, {63, 3, 8}};
    const vec3i eye{63, 9, 8};
    put(grid, hit.solid_voxel_pos);
    const auto serial = grid.occupancy_serial();
    creative_selection selection;
    CHECK_FALSE(apply_brush(grid, hit, edit_action::remove, selection, eye));
    CHECK_FALSE(apply_brush(grid, hit, edit_action::place, selection, eye));
    selection.select(1);
    CHECK_FALSE(apply_brush(grid, hit, edit_action::place, selection, hit.empty_voxel_pos));
    selection.set_brush_size(3);
    const auto refused = apply_brush(grid, hit, edit_action::place, selection, eye);
    REQUIRE_FALSE(refused);
    CHECK(refused.error() == ecs::world_edit_error::unknown_column);
    CHECK(grid.occupancy_serial() == serial);
    CHECK(grid.matter_at(hit.solid_voxel_pos) == voxel{color_ids::white});
    CHECK(grid.matter_at({62, 4, 8}).is_empty());
    selection.set_brush_size(1);
    REQUIRE(apply_brush(grid, hit, edit_action::place, selection, eye));
    CHECK(grid.matter_at(hit.empty_voxel_pos) == *selection.selected());
    REQUIRE(
        apply_brush(grid, {hit.empty_voxel_pos, {63, 4, 8}}, edit_action::remove, selection, eye)
    );
    CHECK(grid.matter_at(hit.empty_voxel_pos).is_empty());
}

TEST_CASE(
    "testbed creative can break the world edge but cannot extend it", "[testbed][creative]"
) {
    ecs::world world;
    ecs::world_grid grid{world, 8};
    grid.register_column({0, 0}, {});
    constexpr int32 top = (content::world_chunk_max_y + 1) * ecs::chunk::size - 1;
    const voxel_pick hit{{2, top, 2}, {2, top + 1, 2}};
    const vec3i eye{2, top + 3, 2};
    put(grid, hit.solid_voxel_pos);
    creative_selection selection;
    selection.select(1);
    const auto refused = apply_brush(grid, hit, edit_action::place, selection, eye);
    REQUIRE_FALSE(refused);
    CHECK(refused.error() == ecs::world_edit_error::outside_world);
    REQUIRE(apply_brush(grid, hit, edit_action::remove, selection, eye));
    CHECK(grid.matter_at(hit.solid_voxel_pos).is_empty());
}
