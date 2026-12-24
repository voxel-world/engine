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

constexpr int32 cells_per_chunk = 64;

auto floor_div(
    int32 a, int32 b
) -> int32 {
    return a >= 0 ? a / b : (a - b + 1) / b;
}

class stepped_column {
public:
    stepped_column(
        overworld_tile_builder& gen, int32 cx, int32 cz, int32 voxels_per_cell
    )
        : voxels_per_cell_{voxels_per_cell} {
        terrain_context ctx{
            .cx              = cx,
            .cz              = cz,
            .voxels_per_cell = voxels_per_cell,
        };
        gen.build_column(ctx);

        for (auto& data : ctx.chunks) {
            const int32 cy = data.coord.y;
            models_.emplace(cy, std::move(data.voxels));
            min_cell_ = std::min(min_cell_, cy * cells_per_chunk);
            max_cell_ = std::max(max_cell_, (cy * cells_per_chunk) + cells_per_chunk - 1);
        }
        solid_ = ctx.solid.size();
    }

    [[nodiscard]] auto chunk_count() const -> std::size_t {
        return models_.size() + solid_;
    }

    [[nodiscard]] auto voxels_per_cell() const -> int32 {
        return voxels_per_cell_;
    }

    [[nodiscard]] auto scale_of_models() const -> int32 {
        return models_.empty() ? 0 : models_.begin()->second.read().world_units_per_voxel();
    }

    [[nodiscard]] auto at(
        int32 x, int32 cell_y, int32 z
    ) const -> color_id {
        const int32 cy = floor_div(cell_y, cells_per_chunk);

        const auto it = models_.find(cy);
        if (it == models_.end()) {
            return color_ids::air;
        }
        return it->second.read().voxel_at({x, cell_y - (cy * cells_per_chunk), z}).color;
    }

    [[nodiscard]] auto surface_cell_of(
        int32 x, int32 z
    ) const -> std::optional<int32> {
        for (int32 cell_y = max_cell_; cell_y >= min_cell_; --cell_y) {
            if (at(x, cell_y, z) != color_ids::air) {
                return cell_y;
            }
        }
        return std::nullopt;
    }

private:
    int32 voxels_per_cell_ = 1;
    int32 min_cell_        = std::numeric_limits<int32>::max();
    int32 max_cell_        = std::numeric_limits<int32>::lowest();
    std::map<int32, vw::content::model_draft> models_;
    std::size_t solid_ = 0;
};

}  // namespace

TEST_CASE(
    "a coarser step keeps the surface within the soil it can shift", "[terrain][lod]"
) {
    terrain_params params{};
    params.plants = false;
    overworld_tile_builder gen{params};

    const stepped_column fine{gen, 0, 0, 1};

    for (const int32 step : {2, 4}) {
        const stepped_column coarse{gen, 0, 0, step};

        const int32 shared = cells_per_chunk / step;
        int32 compared     = 0;

        for (int32 x = 0; x < shared; ++x) {
            for (int32 z = 0; z < shared; ++z) {
                const auto fine_top   = fine.surface_cell_of(x * step, z * step);
                const auto coarse_top = coarse.surface_cell_of(x, z);

                REQUIRE(fine_top.has_value());
                REQUIRE(coarse_top.has_value());

                const int32 drift = std::abs((*coarse_top * step) - *fine_top);
                REQUIRE(drift <= step);

                ++compared;
            }
        }

        REQUIRE(compared == shared * shared);
    }
}

TEST_CASE(
    "a coarser step carries its scale into the models", "[terrain][lod]"
) {
    const terrain_params params{};
    overworld_tile_builder gen{params};

    for (const int32 step : {1, 2, 4}) {
        const stepped_column column{gen, 0, 0, step};

        REQUIRE(column.scale_of_models() == params.world_units_per_voxel * step);
    }
}

TEST_CASE(
    "a coarser step spends fewer chunks on the same world", "[terrain][lod]"
) {
    overworld_tile_builder gen{terrain_params{}};

    const stepped_column fine{gen, 0, 0, 1};
    const stepped_column coarse{gen, 0, 0, 2};

    REQUIRE(coarse.chunk_count() < fine.chunk_count());
}

TEST_CASE(
    "explicit hidden terrain keeps one managed owner before render activation",
    "[terrain][model_store]"
) {
    world w;
    auto draft = content::model_draft::create({64, 64, 64}).value();
    REQUIRE(draft.fill(color_ids::gray[8]));
    const auto source = w.system<model_system>().publish_static(std::move(draft)).value();
    auto staging      = std::make_shared<vw::content::chunk_volume>(source);
    for (const spatial::cube::face face : spatial::cube::faces) {
        staging->set_boundary_slice(face, *source.read());
    }

    chunk terrain{w, {0, 0, 0}, staging};
    REQUIRE_FALSE(terrain.is_drawn());
    REQUIRE(w.registry().alive(terrain.get_entity()));
    REQUIRE_FALSE(w.registry().has<lod_component>(terrain.get_entity()));
    REQUIRE_FALSE(w.registry().has<spatial_component>(terrain.get_entity()));
    REQUIRE_FALSE(w.get<model_component>(terrain.get_entity()).visible);
    REQUIRE(terrain.get_model().valid());
    REQUIRE(terrain.get_model() == w.system<model_system>().resource(terrain.get_entity()));
    const auto owner     = terrain.get_entity();
    const auto reference = terrain.get_model().id();
    const auto revision  = terrain.get_model().read()->revision();
    REQUIRE(terrain.ensure_entity());
    REQUIRE(terrain.is_drawn());
    REQUIRE(terrain.get_entity() == owner);
    REQUIRE(terrain.get_model().id() == reference);
    REQUIRE(terrain.get_model().read()->revision() == revision);
    REQUIRE(w.get<model_component>(owner).visible);
    REQUIRE(w.registry().has<lod_component>(owner));
    REQUIRE(w.registry().has<spatial_component>(owner));
    REQUIRE_FALSE(terrain.ensure_entity());
}

TEST_CASE(
    "terrain construction rejects missing content and rolls back rejected ownership",
    "[terrain][model_store]"
) {
    world w;
    const auto before = ::vw::content::model_diagnostics::inspect(w.system<model_system>().store());
    REQUIRE_THROWS_AS((chunk{w, {0, 0, 0}, nullptr}), std::logic_error);
    auto invalid = std::make_shared<vw::content::chunk_volume>(vw::content::model{});
    REQUIRE_THROWS_AS((chunk{w, {0, 0, 0}, invalid}), std::logic_error);
    REQUIRE(
        content::model_draft::create({65, 64, 64}).error() == content::model_error::invalid_extents
    );
    {
        auto& store = w.system<model_system>().store();
        terrain_chunk_draft partial{.voxels = content::model_draft::create({64, 1, 64}).value()};
        REQUIRE(std::move(partial).publish(store).error() == content::model_error::invalid_extents);
        auto owner  = store.create_dynamic(std::move(partial.voxels)).value();
        auto volume = std::make_shared<content::chunk_volume>(owner.handle());
        world_grid grid{w};
        REQUIRE_THROWS_AS(grid.place_chunk({}, volume), std::logic_error);
        REQUIRE(grid.chunk_count() == 0);
    }
    uint32 models = 0;
    w.registry().for_each<model_component>([&](entity, const model_component&) { ++models; });
    REQUIRE(models == 0);
    REQUIRE(
        ::vw::content::model_diagnostics::inspect(w.system<model_system>().store())
            .active_handles == before.active_handles
    );
    REQUIRE(
        ::vw::content::model_diagnostics::inspect(w.system<model_system>().store()).live_roots ==
        before.live_roots
    );
}

TEST_CASE(
    "terrain imports do not share owners when staging volumes are reused", "[terrain][model_store]"
) {
    world w;
    auto draft = content::model_draft::create({64, 64, 64}).value();
    REQUIRE(draft.set_voxel({1, 2, 3}, color_ids::gray[8]));
    auto source_owner  = w.system<model_system>().store().create_dynamic(std::move(draft)).value();
    const auto source  = source_owner.handle();
    const auto staging = std::make_shared<vw::content::chunk_volume>(source);
    chunk first{w, {0, 0, 0}, staging};
    chunk second{w, {1, 0, 0}, staging};
    REQUIRE(first.get_volume() != second.get_volume());
    REQUIRE(first.get_model().id() != second.get_model().id());
    REQUIRE(staging->voxel_resource() == source);

    auto previous = w.system<model_system>().capture(first.get_entity());
    REQUIRE(previous);
    const auto revision = first.get_model().read()->revision();
    first.set_voxel({1, 2, 3}, color_ids::air);
    REQUIRE(first.get_model().read()->revision() == revision + 1);
    REQUIRE(first.get_color(1, 2, 3).is_empty());
    REQUIRE(previous->read().voxel_at({1, 2, 3}).color == color_ids::gray[8]);
    REQUIRE(second.get_color(1, 2, 3) == color_ids::gray[8]);
    REQUIRE(source.read()->voxel_at({1, 2, 3}).color == color_ids::gray[8]);
    auto edit = source_owner.edit().value();
    REQUIRE(edit.set_voxel({1, 2, 3}, {}));
    REQUIRE(edit.commit());
    REQUIRE(second.get_color(1, 2, 3) == color_ids::gray[8]);

    first.set_voxel({4, 5, 6}, color_ids::gray[8]);
    first.set_state({4, 5, 6}, voxel_state{9});
    REQUIRE(first.get_model().read()->state_at({4, 5, 6}) == voxel_state{9});
    std::vector<vec3i> written;
    first.fill_box({4, 5, 6}, {5, 5, 6}, color_ids::gray[4], true, written);
    REQUIRE(written == std::vector<vec3i>{{5, 5, 6}});
    REQUIRE(first.get_color(4, 5, 6) == color_ids::gray[8]);
    REQUIRE(first.get_color(5, 5, 6) == color_ids::gray[4]);
}

TEST_CASE(
    "empty terrain releases its owner while stale borrowed bridges remain harmless",
    "[terrain][model_store]"
) {
    world w;
    const auto before = ::vw::content::model_diagnostics::inspect(w.system<model_system>().store());
    vw::content::model borrowed;
    std::shared_ptr<vw::content::chunk_volume> bridge;
    entity owner;
    {
        auto input =
            w.system<model_system>()
                .store()
                .create_dynamic(content::model_draft::create({64, 64, 64}).value())
                .value();
        auto staging = std::make_shared<content::chunk_volume>(input.handle());
        chunk terrain{w, {0, 0, 0}, std::move(staging), 1, std::move(input)};
        REQUIRE_FALSE(terrain.is_drawn());
        owner    = terrain.get_entity();
        borrowed = terrain.get_model();
        bridge   = terrain.get_volume();
        REQUIRE(w.registry().alive(owner));
        REQUIRE(borrowed.valid());
        REQUIRE(
            ::vw::content::model_diagnostics::inspect(w.system<model_system>().store())
                .active_handles == before.active_handles + 1
        );
    }
    REQUIRE_FALSE(w.registry().alive(owner));
    REQUIRE_FALSE(borrowed.valid());
    REQUIRE_FALSE(bridge->voxel_resource().valid());
    REQUIRE(
        ::vw::content::model_diagnostics::inspect(w.system<model_system>().store())
            .active_handles == before.active_handles
    );
    REQUIRE(
        ::vw::content::model_diagnostics::inspect(w.system<model_system>().store()).live_roots ==
        before.live_roots
    );
}
