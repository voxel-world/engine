#include <catch2/catch_test_macros.hpp>

import std;

import vw.core;
import vw.world.content;
import vw.world;
import vw.game.worldgen;

using namespace vw;
using namespace vw::ecs;
using namespace vw::game;

namespace {

constexpr int32 side   = 64;
constexpr int32 ground = 10;

class meadow {
public:
    meadow() : grid_{world_} {
        auto model = vw::content::model_draft::create({side, side, side});
        for (int32 y = 0; y <= ground; ++y) {
            for (int32 z = 0; z < side; ++z) {
                for (int32 x = 0; x < side; ++x) {
                    model
                        ->set_voxel(
                            {x, y, z}, y == ground ? color_ids::green[4] : color_ids::brown[4]
                        )
                        .value();
                }
            }
        }
        volume_ = std::make_shared<vw::content::chunk_volume>(
            world_.system<vw::ecs::model_system>().publish_static(std::move(*model)).value()
        );
        volume_ = grid_.place_chunk({0, 0, 0}, volume_)->get_volume();
        grid_.register_column({0, 0}, {0});
    }

    [[nodiscard]] auto grid() -> world_grid& {
        return grid_;
    }

    [[nodiscard]] auto volume() const -> const vw::content::chunk_volume& {
        return *volume_;
    }

    [[nodiscard]] auto units_at(
        vec3i at
    ) const -> vec3i {
        return at * grid_.world_units_per_voxel();
    }

private:
    ecs::world world_;
    world_grid grid_;
    std::shared_ptr<vw::content::chunk_volume> volume_;
};

class generated_column {
public:
    generated_column(
        const perlin_terrain_generator::params& params, int32 cx, int32 cz
    )
        : gen_{params} {
        terrain_context ctx{
            .cx = cx,
            .cz = cz,
        };
        gen_.generate(ctx);
        for (auto& data : ctx.chunks) {
            const int32 cy = data.coord.y;
            chunks_.emplace(cy, std::move(data));
        }
    }

    [[nodiscard]] auto color_at(
        int32 x, int32 wy, int32 z
    ) const -> color_id {
        const int32 cy = wy >= 0 ? wy / side : ((wy - side) + 1) / side;
        const auto it  = chunks_.find(cy);
        return it == chunks_.end() ?
            color_ids::air :
            it->second.voxels.read().voxel_at({x, wy - (cy * side), z}).color;
    }

    template <typename F>
    auto for_each_grass(
        F&& f
    ) const -> void {
        for (const auto& [cy, volume] : chunks_) {
            volume.cover.for_each([&](const vw::content::cover_layer::entry& e) {
                f(vec3i{e.support.x, (cy * side) + e.support.y, e.support.z}, e.form);
            });
        }
    }

    [[nodiscard]] auto grass_count() const -> int32 {
        int32 count = 0;
        for_each_grass([&count](vec3i, uint8) { ++count; });
        return count;
    }

private:
    perlin_terrain_generator gen_;
    std::map<int32, terrain_chunk_draft> chunks_;
};

auto flat_params(
    float32 density
) -> perlin_terrain_generator::params {
    perlin_terrain_generator::params p{};
    p.caves  = false;
    p.plants = false;
    p.island = false;

    plains_biome plains{};
    plains.cover.density = density;
    p.biomes             = {plains};
    return p;
}

}  // namespace

TEST_CASE(
    "a cover layer keeps one form per support and forgets a zero", "[world][cover]"
) {
    vw::content::cover_layer layer{std::vector<vw::content::cover_layer::entry>{
        {.support = {5, 2, 7}, .form = 3},
        {.support = {1, 0, 0}, .form = 1},
        {.support = {5, 2, 7}, .form = 9},
        {.support = {2, 2, 2}, .form = 0},
    }};

    REQUIRE(layer.size() == 2);
    REQUIRE(layer.form_at({5, 2, 7}) != 0);
    REQUIRE(layer.form_at({1, 0, 0}) == 1);
    REQUIRE(layer.form_at({2, 2, 2}) == 0);

    const uint64 before = layer.revision();
    REQUIRE_FALSE(layer.set({1, 0, 0}, 1));
    REQUIRE(layer.revision() == before);

    REQUIRE(layer.set({1, 0, 0}, 4));
    REQUIRE(layer.form_at({1, 0, 0}) == 4);
    REQUIRE(layer.revision() > before);

    REQUIRE(layer.set({1, 0, 0}, 0));
    REQUIRE(layer.form_at({1, 0, 0}) == 0);
    REQUIRE(layer.size() == 1);
    REQUIRE_FALSE(layer.set({-1, 0, 0}, 2));
}

TEST_CASE(
    "two layers never share a revision", "[world][cover]"
) {
    const vw::content::cover_layer first;
    const vw::content::cover_layer second;
    REQUIRE(first.revision() != second.revision());
}

TEST_CASE(
    "imported flora occupies negative known air above its support chunk", "[world][cover]"
) {
    world w;
    world_grid grid{w};
    auto model = vw::content::model_draft::create({side, side, side});
    std::vector<vw::content::cover_layer::entry> entries;
    for (int32 x = 0; x < 32; ++x) {
        model->set_voxel({x, 63, 5}, color_ids::green[4]).value();
        entries.push_back({.support = {x, 63, 5}, .form = 2});
    }
    const vec3i support_chunk{-1, -1, -1};
    static_cast<void>(grid.place_chunk(
        support_chunk,
        std::make_shared<vw::content::chunk_volume>(
            w.system<vw::ecs::model_system>().publish_static(std::move(*model)).value(),
            vw::content::cover_layer{entries}
        )
    ));
    const auto entities = w.registry().alive_entities().size();
    CHECK(grid.read_cover(support_chunk).empty());
    grid.register_column({-1, -1}, {-1});
    CHECK(w.registry().alive_entities().size() == entities);
    CHECK(grid.find_chunk({-1, 0, -1}) == nullptr);
    REQUIRE(grid.read_cover(support_chunk).size() == 32);
    grid.read_cover(support_chunk).for_each([&](const cover_entry& entry) {
        const vec3i occupied = support_chunk * side + entry.support + vec3i{0, 1, 0};
        CHECK(occupied.y == 0);
        CHECK(grid.cover_at(occupied) == 2);
        CHECK(
            grid.cell_at(occupied) ==
            cell{.kind = occupant_kind::grass, .look = color_ids::green[4], .form = 2}
        );
    });
    CHECK(grid.cover_import_reports().empty());
    const vec3i removed{-64, 0, -59};
    const vec3i changed{-63, 0, -59};
    grid.clear_cell(removed);
    REQUIRE(grid.plant_cover(changed, 4));
    const auto revision = grid.read_cover(support_chunk).revision();
    grid.register_column({-1, -1}, {-1});
    CHECK(grid.cover_at(removed) == 0);
    CHECK(grid.cover_at(changed) == 4);
    CHECK(grid.read_cover(support_chunk).size() == 31);
    CHECK(grid.read_cover(support_chunk).revision() == revision);
    CHECK(w.registry().alive_entities().size() == entities);
    grid.unload_column({-1, -1});
    CHECK(grid.read_cover(support_chunk).empty());
    CHECK(grid.cover_at(changed) == 0);
    CHECK_FALSE(grid.cell_at(changed));
}

TEST_CASE(
    "cover import reports invalid terrain and support rather than hiding them", "[world][cover]"
) {
    world w;
    world_grid grid{w};
    auto model = vw::content::model_draft::create({side, side, side});
    model->set_voxel({1, 1, 1}, color_ids::green[4]).value();
    model->set_voxel({1, 2, 1}, color_ids::gray[8]).value();
    model->set_voxel({2, 1, 2}, color_ids::green[4]).value();
    const std::array<vw::content::cover_layer::entry, 3> entries{{
        {.support = {1, 1, 1}, .form = 1},
        {.support = {2, 1, 2}, .form = 255},
        {.support = {3, 1, 3}, .form = 1},
    }};
    static_cast<void>(grid.place_chunk(
        {0, 0, 0},
        std::make_shared<vw::content::chunk_volume>(
            w.system<vw::ecs::model_system>().publish_static(std::move(*model)).value(),
            vw::content::cover_layer{entries}
        )
    ));
    grid.register_column({0, 0}, {0});
    REQUIRE(grid.cover_import_reports().size() == 3);
    const auto reports = grid.cover_import_reports();
    CHECK(std::ranges::any_of(reports, [](const cover_import_report& report) {
        return report.support == vec3i{1, 1, 1} && report.reason == cover_import_reason::terrain;
    }));
    CHECK(std::ranges::any_of(reports, [](const cover_import_report& report) {
        return report.support == vec3i{2, 1, 2} &&
            report.reason == cover_import_reason::invalid_form;
    }));
    CHECK(std::ranges::any_of(reports, [](const cover_import_report& report) {
        return report.support == vec3i{3, 1, 3} &&
            report.reason == cover_import_reason::missing_support;
    }));
    CHECK(grid.read_cover({0, 0, 0}).empty());
    grid.clear_cover_import_reports();
    CHECK(grid.cover_import_reports().empty());
    grid.register_column({0, 0}, {0});
    CHECK(grid.cover_import_reports().empty());
}

TEST_CASE(
    "cover import rejects transport support outside a terrain chunk", "[world][cover]"
) {
    world w;
    world_grid grid{w};
    auto model = vw::content::model_draft::create({side, side, side});
    model->set_voxel({5, 3, 7}, color_ids::green[4]).value();
    const std::array<vw::content::cover_layer::entry, 3> entries{{
        {.support = {64, 1, 1}, .form = 1},
        {.support = {1, 255, 1}, .form = 2},
        {.support = {5, 3, 7}, .form = 3},
    }};
    static_cast<void>(grid.place_chunk(
        {0, 0, 0},
        std::make_shared<vw::content::chunk_volume>(
            w.system<vw::ecs::model_system>().publish_static(std::move(*model)).value(),
            vw::content::cover_layer{entries}
        )
    ));
    grid.register_column({0, 0}, {0});
    REQUIRE(grid.cover_import_reports().size() == 2);
    for (const auto& report : grid.cover_import_reports()) {
        CHECK(report.reason == cover_import_reason::invalid_support);
        CHECK(report.source_chunk == vec3i{0, 0, 0});
    }
    CHECK(std::ranges::any_of(grid.cover_import_reports(), [](const cover_import_report& report) {
        return report.support == vec3i{64, 1, 1};
    }));
    CHECK(std::ranges::any_of(grid.cover_import_reports(), [](const cover_import_report& report) {
        return report.support == vec3i{1, 255, 1};
    }));
    REQUIRE(grid.read_cover({0, 0, 0}).size() == 1);
    CHECK(grid.cover_at({5, 4, 7}) == 3);
    CHECK(grid.cover_at({64, 2, 1}) == 0);
    CHECK(grid.cover_at({1, 256, 1}) == 0);
}

TEST_CASE(
    "returning procedural flora yields to a retained cross column fixture",
    "[world][cover][fixture]"
) {
    world w;
    world_grid grid{w, 1};
    const auto load = [&](vec2i column, vw::content::cover_layer payload = {}) {
        auto model = vw::content::model_draft::create({side, side, side});
        for (int32 z = 0; z < side; ++z) {
            for (int32 x = 0; x < side; ++x) {
                model->set_voxel({x, 0, z}, color_ids::green[4]).value();
            }
        }
        static_cast<void>(grid.place_chunk(
            {column.x, 0, column.y},
            std::make_shared<vw::content::chunk_volume>(
                w.system<vw::ecs::model_system>().publish_static(std::move(*model)).value(),
                std::move(payload)
            )
        ));
        grid.register_column(column, {0});
    };
    load({0, 0});
    load({1, 0});
    const entity owner =
        w.create().with<transform_component>().with<spatial_component>().get_entity();
    w.edit<transform_component>(owner).set_position({64.0F, 1.0F, 4.0F});
    w.edit<spatial_component>(owner).layer = spatial_layer::fixture;
    w.modify(owner)
        .with(
            collider_component{{collider_box{
                .name     = "body",
                .position = {0.0F, 1.0F, 0.0F},
                .size     = {2.0F, 2.0F, 2.0F},
                .layers   = spatial_layer::solid
            }}}
        )
        .with<fixture_component>();
    REQUIRE(grid.seat_fixture(owner));
    REQUIRE(grid.fixture_at({64, 1, 4}) == owner);
    grid.unload_column({1, 0});
    REQUIRE(w.get<fixture_component>(owner).is_seated());
    const std::array<vw::content::cover_layer::entry, 2> entries{{
        {.support = {0, 0, 4}, .form = 1},
        {.support = {5, 0, 5}, .form = 2},
    }};
    load({1, 0}, vw::content::cover_layer{entries});
    REQUIRE(grid.cover_import_reports().size() == 1);
    CHECK(grid.cover_import_reports()[0].reason == cover_import_reason::fixture);
    CHECK(grid.cover_import_reports()[0].source_chunk == vec3i{1, 0, 0});
    CHECK(grid.cover_import_reports()[0].support == vec3i{0, 0, 4});
    CHECK(grid.cover_at({64, 1, 4}) == 0);
    CHECK(grid.cover_at({69, 1, 5}) == 2);
    CHECK(grid.fixture_at({64, 1, 4}) == owner);
    CHECK(w.get<fixture_component>(owner).is_seated());
    CHECK_FALSE(w.get<fixture_component>(owner).is_broken());
    CHECK(grid.take_broken_fixtures().empty());
    CHECK(grid.get_fixtures().size() == 1);
    CHECK(w.system<physics_system>().space().body_count() == 1);
}

TEST_CASE(
    "a cell answers who holds it", "[world][cover]"
) {
    meadow m;
    auto& grid = m.grid();

    REQUIRE(
        grid.cell_at({3, ground, 3}) ==
        cell{.kind = occupant_kind::terrain, .look = color_ids::green[4]}
    );
    REQUIRE(grid.cell_at({3, ground + 1, 3}) == cell{});
    REQUIRE_FALSE(grid.cell_at({side + 3, ground + 1, 3}).has_value());

    REQUIRE(grid.plant_cover({3, ground + 1, 3}, 2).has_value());

    const auto grass = grid.cell_at({3, ground + 1, 3});
    REQUIRE(grass == cell{.kind = occupant_kind::grass, .look = color_ids::green[4], .form = 2});
    REQUIRE(grass->traits() == cell_traits{});
    REQUIRE(traits_of(occupant_kind::terrain).solid);
    REQUIRE(grid.cell_at({3, ground + 2, 3}) == cell{});
}

TEST_CASE(
    "grass is planted only on ground, into an empty cell", "[world][cover]"
) {
    meadow m;
    auto& grid = m.grid();

    REQUIRE_FALSE(grid.plant_cover({3, ground, 3}, 1).has_value());
    REQUIRE_FALSE(grid.plant_cover({3, ground + 2, 3}, 1).has_value());
    REQUIRE_FALSE(grid.plant_cover({side + 3, ground + 1, 3}, 1).has_value());
    REQUIRE_FALSE(grid.plant_cover({3, ground + 1, 3}, 0).has_value());
    REQUIRE_FALSE(grid.plant_cover({3, ground + 1, 3}, cover_form_count + 1).has_value());
    REQUIRE(m.grid().read_cover({0, 0, 0}).empty());
}

TEST_CASE(
    "a block put into grass pushes it out, digging under it takes it away", "[world][cover]"
) {
    meadow m;
    auto& grid = m.grid();

    REQUIRE(grid.plant_cover({3, ground + 1, 3}, 1).has_value());
    REQUIRE(grid.plant_cover({8, ground + 1, 8}, 1).has_value());

    grid.set_voxel(m.units_at({3, ground + 1, 3}), color_ids::gray[10]);
    REQUIRE(grid.cell_at({3, ground + 1, 3})->kind == occupant_kind::terrain);
    REQUIRE(grid.cell_at({3, ground + 2, 3}) == cell{});

    grid.set_voxel(m.units_at({8, ground, 8}), color_ids::air);
    REQUIRE(grid.cell_at({8, ground + 1, 8}) == cell{});
    REQUIRE(m.grid().read_cover({0, 0, 0}).empty());
}

TEST_CASE(
    "clearing a cell removes whoever holds it", "[world][cover]"
) {
    meadow m;
    auto& grid = m.grid();

    REQUIRE(grid.plant_cover({3, ground + 1, 3}, 1).has_value());
    grid.clear_cell({3, ground + 1, 3});
    REQUIRE(grid.cell_at({3, ground + 1, 3}) == cell{});
    REQUIRE(grid.cell_at({3, ground, 3})->kind == occupant_kind::terrain);

    REQUIRE(grid.plant_cover({4, ground + 1, 4}, 1).has_value());
    grid.clear_cell({4, ground, 4});
    REQUIRE(grid.cell_at({4, ground, 4}) == cell{});
    REQUIRE(grid.cell_at({4, ground + 1, 4}) == cell{});
}

TEST_CASE(
    "planting grass does not touch the terrain mesh", "[world][cover]"
) {
    meadow m;
    const auto identity = m.volume().read_voxels().revision();

    REQUIRE(m.grid().plant_cover({3, ground + 1, 3}, 1).has_value());
    m.grid().clear_cell({3, ground + 1, 3});

    REQUIRE(m.volume().read_voxels().revision() == identity);
}

TEST_CASE(
    "generated grass stands on the grass layer, one cell above the surface", "[world][cover]"
) {
    const generated_column column{flat_params(0.5F), 0, 0};

    REQUIRE(column.grass_count() > 0);
    column.for_each_grass([&column](vec3i support, uint8 form) {
        INFO("grass at " << support.x << "," << support.y << "," << support.z);
        REQUIRE(form >= 1);
        REQUIRE(form <= cover_form_count);
        REQUIRE(color_ids::green.contains(column.color_at(support.x, support.y, support.z)));
        REQUIRE(column.color_at(support.x, support.y + 1, support.z) == color_ids::air);
    });
}

TEST_CASE(
    "grass density goes from bare ground to a full lawn", "[world][cover]"
) {
    REQUIRE(generated_column{flat_params(0.0F), 0, 0}.grass_count() == 0);
    REQUIRE(generated_column{flat_params(1.0F), 0, 0}.grass_count() == side * side);

    const int32 half = generated_column{flat_params(0.5F), 0, 0}.grass_count();
    REQUIRE(half > (side * side) / 10);
    REQUIRE(half < (side * side) * 9 / 10);
}

TEST_CASE(
    "the same seed grows the same grass", "[world][cover]"
) {
    const generated_column first{flat_params(0.5F), 1, -2};
    const generated_column second{flat_params(0.5F), 1, -2};

    std::vector<std::pair<vec3i, uint8>> a;
    std::vector<std::pair<vec3i, uint8>> b;
    first.for_each_grass([&a](vec3i at, uint8 form) { a.emplace_back(at, form); });
    second.for_each_grass([&b](vec3i at, uint8 form) { b.emplace_back(at, form); });

    REQUIRE_FALSE(a.empty());
    REQUIRE(a == b);
}

TEST_CASE(
    "no grass grows on the stone of steep hills", "[world][cover]"
) {
    perlin_terrain_generator::params p{};
    p.caves  = false;
    p.plants = false;
    p.island = false;

    hills_biome hills{};
    hills.cover.density   = 1.0F;
    hills.height          = 120.0F;
    hills.shape.frequency = 0.02F;
    p.biomes              = {hills};

    const generated_column column{p, 0, 0};
    REQUIRE(column.grass_count() > 0);
    REQUIRE(column.grass_count() < side * side);
    column.for_each_grass([&column](vec3i support, uint8) {
        REQUIRE(color_ids::green.contains(column.color_at(support.x, support.y, support.z)));
    });
}

TEST_CASE(
    "grass grows taller deeper inside its patch", "[world][cover]"
) {
    const generated_column column{flat_params(0.7F), 0, 0};

    std::array<int32, grass_height_classes> seen{};
    column.for_each_grass([&seen](vec3i, uint8 form) {
        if (form >= 1 && form <= grass_form_count) {
            ++seen[grass_height_class_of(form)];
        }
    });

    for (uint8 height_class = 0; height_class < grass_height_classes; ++height_class) {
        INFO("class " << static_cast<int32>(height_class));
        REQUIRE(seen[height_class] > 0);
    }
}

TEST_CASE(
    "flowers grow inside the grass only as often as the biome asks", "[world][cover]"
) {
    auto params                                                 = flat_params(1.0F);
    std::get<plains_biome>(params.biomes[0]).cover.flower_share = 0.0F;
    int32 flowers                                               = 0;
    generated_column{params, 0, 0}.for_each_grass([&flowers](vec3i, uint8 form) {
        flowers += is_flower_form(form) ? 1 : 0;
    });
    REQUIRE(flowers == 0);

    std::get<plains_biome>(params.biomes[0]).cover.flower_share = 1.0F;
    int32 grass                                                 = 0;
    generated_column{params, 0, 0}.for_each_grass([&grass](vec3i, uint8 form) {
        grass += is_flower_form(form) ? 0 : 1;
    });
    REQUIRE(grass == 0);

    std::get<plains_biome>(params.biomes[0]).cover.flower_share = 0.06F;
    int32 some                                                  = 0;
    int32 all                                                   = 0;
    generated_column{params, 0, 0}.for_each_grass([&](vec3i, uint8 form) {
        some += is_flower_form(form) ? 1 : 0;
        ++all;
    });
    REQUIRE(some > 0);
    REQUIRE(some < all / 5);
}

TEST_CASE(
    "a planted flower is a cell of its own kind", "[world][cover]"
) {
    meadow m;
    REQUIRE(m.grid().plant_cover({3, ground + 1, 3}, flower_form_of(2, 1)).has_value());

    const auto flower = m.grid().cell_at({3, ground + 1, 3});
    REQUIRE(flower->kind == occupant_kind::flower);
    REQUIRE(flower->traits() == cell_traits{});

    m.grid().clear_cell({3, ground + 1, 3});
    REQUIRE(m.grid().cell_at({3, ground + 1, 3}) == cell{});
}

TEST_CASE(
    "the grid keeps the material a voxel was put with and drops it with the voxel",
    "[world][material]"
) {
    meadow m;
    auto& grid = m.grid();

    const vec3i at = m.units_at({5, ground + 1, 5});
    grid.set_voxel(at, voxel{color_ids::amber[8], material_ids::lamp});

    REQUIRE(grid.get_color(at) == color_ids::amber[8]);
    REQUIRE(grid.get_voxel(at) == voxel{color_ids::amber[8], material_ids::lamp});
    REQUIRE(grid.get_voxel(m.units_at({5, ground, 5})) == voxel{color_ids::green[4]});

    grid.set_voxel(at, color_ids::air);
    REQUIRE(grid.get_voxel(at) == voxel{});
    REQUIRE(m.volume().read_voxels().voxel_at({5, ground + 1, 5}).material == material_ids::inert);
}
