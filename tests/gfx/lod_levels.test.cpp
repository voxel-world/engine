#include <catch2/catch_test_macros.hpp>

import std;

import vw.core;
import vw.world.content;
import vw.world;
import vw.game.worldgen;
import vw.gfx;
import vw.testing;

using namespace vw;
using namespace vw::ecs;
using namespace vw::game;
using namespace vw::gfx;

namespace {

constexpr float32 base = 100.0F;

auto place(
    world& w, vec3f at
) -> entity {
    auto model = vw::content::model_draft::create({4, 4, 4}).value();
    model.fill(color_ids::green[4]).value();

    const auto ent =
        w.create()
            .with<transform_component>()
            .with<model_component>()
            .with<lod_component>()
            .get_entity();
    w.system<ecs::model_system>().replace_content(ent, std::move(model)).value();
    w.edit<ecs::transform_component>(ent).set_position(at);
    return ent;
}

auto place_viewer(
    world& w, vec3f at
) -> entity {
    const auto ent =
        w.create().with<transform_component>().with<world_view_component>().get_entity();
    w.edit<ecs::transform_component>(ent).set_position(at);
    return ent;
}

}  // namespace

TEST_CASE(
    "the level climbs with distance and stops at the last one", "[world][lod]"
) {
    REQUIRE(lod_system::pick_level(0.0F, base, 0) == 0);
    REQUIRE(lod_system::pick_level(base * 1.9F, base, 0) == 0);
    REQUIRE(lod_system::pick_level(base * 2.0F, base, 0) == 1);
    REQUIRE(lod_system::pick_level(base * 4.0F, base, 0) == 2);
    REQUIRE(lod_system::pick_level(base * 8.0F, base, 0) == 3);
    REQUIRE(lod_system::pick_level(base * 1000.0F, base, 0) == 3);
}

TEST_CASE(
    "without a base distance every model stays at full detail", "[world][lod]"
) {
    for (const float32 distance : {0.0F, 100.0F, 100000.0F}) {
        REQUIRE(lod_system::pick_level(distance, 0.0F, 0) == 0);
        REQUIRE(lod_system::pick_level(distance, 0.0F, 3) == 0);
    }
}

TEST_CASE(
    "a level once taken is not given back at the same distance", "[world][lod]"
) {
    const float32 edge = base * 2.0F;

    REQUIRE(lod_system::pick_level(edge - 1.0F, base, 0) == 0);
    REQUIRE(lod_system::pick_level(edge - 1.0F, base, 1) == 1);

    const float32 release = edge * lod_system::hysteresis_release;
    REQUIRE(lod_system::pick_level(release + 1.0F, base, 1) == 1);
    REQUIRE(lod_system::pick_level(release - 1.0F, base, 1) == 0);
}

TEST_CASE(
    "jitter across a threshold does not flip the level twice", "[world][lod]"
) {
    const float32 edge = base * 2.0F;

    uint32 level = 0;
    uint32 flips = 0;

    for (int32 i = 0; i < 20; ++i) {
        const float32 distance = (i % 2 == 0) ? edge + 1.0F : edge - 1.0F;
        const uint32 next      = lod_system::pick_level(distance, base, level);
        if (next != level) {
            ++flips;
            level = next;
        }
    }

    REQUIRE(flips == 1);
    REQUIRE(level == 1);
}

TEST_CASE(
    "the system measures distance without height", "[world][lod]"
) {
    world w;
    install_presentation(w);
    auto& lod = w.system<lod_system>();

    lod.set_default_base_distance(base);
    place_viewer(w, vec3f{0.0F, 0.0F, 0.0F});

    const auto low  = place(w, vec3f{base * 4.0F, 0.0F, 0.0F});
    const auto high = place(w, vec3f{base * 4.0F, base * 40.0F, 0.0F});
    const auto near = place(w, vec3f{0.0F, base * 40.0F, 0.0F});

    w.step();

    REQUIRE(w.get<lod_level_component>(low).level == 2);
    REQUIRE(w.get<lod_level_component>(high).level == 2);
    REQUIRE(w.get<lod_level_component>(near).level == 0);
}

TEST_CASE(
    "a level change asks the renderer for a new mesh", "[world][lod]"
) {
    world w;
    install_presentation(w);
    auto& lod = w.system<lod_system>();

    lod.set_default_base_distance(base);
    const auto viewer = place_viewer(w, vec3f{0.0F, 0.0F, 0.0F});
    const auto ent    = place(w, vec3f{0.0F, 0.0F, 0.0F});

    w.step();
    REQUIRE(w.get<lod_level_component>(ent).level == 0);

    w.edit<ecs::transform_component>(viewer).set_position(vec3f{base * 8.0F, 0.0F, 0.0F});
    w.step();

    REQUIRE(w.get<lod_level_component>(ent).level == 3);

    const auto& changed = w.changed<model_component>();
    REQUIRE(std::ranges::find(changed, ent) != changed.end());

    w.step();
    REQUIRE(lod.get_stats().raised == 0);
    REQUIRE(lod.get_stats().lowered == 0);
}

TEST_CASE(
    "a per-entity distance overrides the default", "[world][lod]"
) {
    world w;
    install_presentation(w);
    auto& lod = w.system<lod_system>();

    lod.set_default_base_distance(base);
    place_viewer(w, vec3f{0.0F, 0.0F, 0.0F});

    const auto plain   = place(w, vec3f{base * 4.0F, 0.0F, 0.0F});
    const auto patient = place(w, vec3f{base * 4.0F, 0.0F, 0.0F});

    w.edit<lod_component>(patient).base_distance = base * 4.0F;

    w.step();

    REQUIRE(w.get<lod_level_component>(plain).level == 2);
    REQUIRE(w.get<lod_level_component>(patient).level == 0);
}

TEST_CASE(
    "the stats count every model at the level it holds", "[world][lod]"
) {
    world w;
    install_presentation(w);
    auto& lod = w.system<lod_system>();

    lod.set_default_base_distance(base);
    place_viewer(w, vec3f{0.0F, 0.0F, 0.0F});

    place(w, vec3f{0.0F, 0.0F, 0.0F});
    place(w, vec3f{base * 2.0F, 0.0F, 0.0F});
    place(w, vec3f{base * 4.0F, 0.0F, 0.0F});
    place(w, vec3f{base * 5.0F, 0.0F, 0.0F});
    place(w, vec3f{base * 8.0F, 0.0F, 0.0F});

    w.step();

    const auto& stats = lod.get_stats();

    REQUIRE(stats.entities == 5);
    REQUIRE(stats.at_level[0] == 1);
    REQUIRE(stats.at_level[1] == 1);
    REQUIRE(stats.at_level[2] == 2);
    REQUIRE(stats.at_level[3] == 1);

    const auto counted = std::accumulate(stats.at_level.begin(), stats.at_level.end(), 0U);
    REQUIRE(counted == stats.entities);

    w.step();

    REQUIRE(lod.get_stats().raised == 0);
    REQUIRE(lod.get_stats().at_level[2] == 2);
}

TEST_CASE(
    "a per-level distance overrides the geometric ladder", "[world][lod]"
) {
    world w;
    install_presentation(w);
    auto& lod = w.system<lod_system>();

    lod.set_default_base_distance(base);
    lod.set_level_distance(2, base * 1.5F);
    lod.set_level_distance(3, base * 2.0F);

    place_viewer(w, vec3f{0.0F, 0.0F, 0.0F});

    const auto ent = place(w, vec3f{base * 2.0F, 0.0F, 0.0F});

    w.step();

    REQUIRE(w.get<lod_level_component>(ent).level == 3);
    REQUIRE(lod.get_level_distances()[1] == base * 2.0F);
    REQUIRE(lod.get_level_distances()[2] == base * 1.5F);
}

TEST_CASE(
    "a level parked at zero stops the ladder there", "[world][lod]"
) {
    world w;
    install_presentation(w);
    auto& lod = w.system<lod_system>();

    lod.set_default_base_distance(base);
    lod.set_level_distance(2, 0.0F);

    place_viewer(w, vec3f{0.0F, 0.0F, 0.0F});

    const auto near = place(w, vec3f{base * 2.0F, 0.0F, 0.0F});
    const auto far  = place(w, vec3f{base * 1000.0F, 0.0F, 0.0F});

    w.step();

    REQUIRE(w.get<lod_level_component>(near).level == 1);
    REQUIRE(w.get<lod_level_component>(far).level == 1);

    const auto& stats = lod.get_stats();
    REQUIRE(stats.at_level[2] == 0);
    REQUIRE(stats.at_level[3] == 0);
}

TEST_CASE(
    "rebuilding the base wipes a hand-set level", "[world][lod]"
) {
    world w;
    install_presentation(w);
    auto& lod = w.system<lod_system>();

    lod.set_default_base_distance(base);
    lod.set_level_distance(2, base * 1.5F);
    REQUIRE(lod.get_level_distances()[2] == base * 1.5F);

    lod.set_default_base_distance(base);
    REQUIRE(lod.get_level_distances()[2] == base * 4.0F);
}

TEST_CASE(
    "a model without the component keeps its full detail", "[world][lod]"
) {
    world w;
    install_presentation(w);
    auto& lod = w.system<lod_system>();

    lod.set_default_base_distance(base);
    place_viewer(w, vec3f{0.0F, 0.0F, 0.0F});

    auto model = vw::content::model_draft::create({4, 4, 4}).value();
    model.fill(color_ids::green[4]).value();

    const auto prop = w.create().with<transform_component>().with<model_component>().get_entity();
    w.system<ecs::model_system>().replace_content(prop, std::move(model)).value();
    w.edit<ecs::transform_component>(prop).set_position(vec3f{base * 8.0F, 0.0F, 0.0F});

    const auto chunk = place(w, vec3f{base * 8.0F, 0.0F, 0.0F});

    w.step();

    REQUIRE(w.get<lod_level_component>(chunk).level == 3);
    REQUIRE_FALSE(w.has<lod_level_component>(prop));
    REQUIRE(lod.get_stats().entities == 1);
}

TEST_CASE(
    "a model moved while the viewer stands still takes its new level", "[world][lod]"
) {
    world w;
    install_presentation(w);
    w.system<lod_system>().set_default_base_distance(base);
    place_viewer(w, vec3f{0.0F, 0.0F, 0.0F});
    const auto near  = place(w, vec3f{base * 0.5F, 0.0F, 0.0F});
    const auto other = place(w, vec3f{base * 4.0F, 0.0F, 0.0F});

    w.step();
    REQUIRE(w.get<lod_level_component>(near).level == 0);
    REQUIRE(w.get<lod_level_component>(other).level == 2);

    w.step();
    w.edit<ecs::transform_component>(near).set_position(vec3f{base * 4.0F, 0.0F, 0.0F});
    w.step();
    REQUIRE(w.get<lod_level_component>(near).level == 2);
}

TEST_CASE(
    "a viewer stepping past the nearest threshold moves the levels", "[world][lod]"
) {
    world w;
    install_presentation(w);
    w.system<lod_system>().set_default_base_distance(base);
    const auto viewer = place_viewer(w, vec3f{0.0F, 0.0F, 0.0F});
    const auto model  = place(w, vec3f{base * 2.5F, 0.0F, 0.0F});

    w.step();
    REQUIRE(w.get<lod_level_component>(model).level == 1);

    for (int32 step = 1; step <= 20; ++step) {
        w.edit<ecs::transform_component>(viewer).set_position(
            vec3f{-base * 0.1F * static_cast<float32>(step), 0.0F, 0.0F}
        );
        w.step();
    }
    REQUIRE(w.get<lod_level_component>(model).level == 2);

    for (int32 step = 0; step <= 20; ++step) {
        w.edit<ecs::transform_component>(viewer).set_position(
            vec3f{-base * 2.0F + (base * 0.1F * static_cast<float32>(step)), 0.0F, 0.0F}
        );
        w.step();
    }
    REQUIRE(w.get<lod_level_component>(model).level == 1);
}

TEST_CASE(
    "a world with a viewer and no levelled models steps safely", "[world][lod]"
) {
    world w;
    install_presentation(w);
    w.system<lod_system>().set_default_base_distance(base);
    const auto viewer = place_viewer(w, vec3f{0.0F, 0.0F, 0.0F});

    for (int32 i = 0; i < 4; ++i) {
        w.step();
    }
    w.edit<ecs::transform_component>(viewer).set_position(vec3f{1.0F, 0.0F, 0.0F});
    w.step();
    w.step();

    const auto model = place(w, vec3f{base * 5.0F, 0.0F, 0.0F});
    w.step();
    REQUIRE(w.get<lod_level_component>(model).level == 2);
}

namespace {

constexpr int32 view_distance = 2;

auto shallow_params() -> terrain_params {
    terrain_params p{};
    p.world_bottom_y = -192;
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
        w.edit<world_view_component>(viewer_).shells = {
            .near      = {.radius = 1, .half_height = 1},
            .visible   = {.radius = view_distance, .half_height = 4},
            .far_tiles = 1,
        };

        settle();
    }

    auto install(
        const terrain_params& params
    ) -> void {
        auto& gs = world_->system<world_grid_system>();

        gs.set_grid(std::make_unique<world_grid>(*world_, 8));
        gs.set_generator(
            std::make_unique<generation_queue>(
                vw::content::world_store::in_memory({}, {}),
                std::make_unique<overworld_tile_builder>(
                    params, world_settings{.region_radius = std::nullopt}
                ),
                *executor_,
                8
            )
        );
        first_seen_.clear();
    }

    auto settle() -> void {
        auto& gs = world_->system<world_grid_system>();

        int32 quiet = 0;

        const auto ready = testing::wait_for_background_work([&] {
            world_->update(0.016F);
            observe_();
            quiet = gs.streaming_settled() && placed_this_frame_ == 0 ? quiet + 1 : 0;
            return quiet >= quiet_frames_();
        });
        INFO(
            "quiet "
            << quiet << " required " << quiet_frames_() << " streaming " << gs.streaming_settled()
            << " chunks " << gs.get_stats().loaded_count << " reads "
            << gs.get_stats().reads_pending << " tiles " << gs.status().tiles_pending
        );
        REQUIRE(ready);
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

TEST_CASE(
    "a level change hands the chunk its neighbour slices back", "[world][grid][lod]"
) {
    task_executor jobs;
    world w;
    install_presentation(w);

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
            const vec3i beside = spatial::cube::normal_offset(face);
            surrounded         = surrounded && (beside.y != 0 || grid.has_chunk(coord + beside));
        }
        if (surrounded) {
            picked = coord;
            owner  = c.get_entity();
        }
    });

    REQUIRE(owner.is_valid());

    auto& volume = *grid.get_chunk(picked)->get_volume();

    const auto held_slices = [&] {
        return std::ranges::count_if(spatial::cube::faces, [&](spatial::cube::face face) {
            return volume.has_boundary_slice(face);
        });
    };
    const auto before = held_slices();
    REQUIRE(before >= 4);

    volume.release_boundary();
    for (const spatial::cube::face face : spatial::cube::faces) {
        REQUIRE_FALSE(volume.has_boundary_slice(face));
    }

    lod.set_default_base_distance(1.0F);
    w.step();

    REQUIRE(w.get<lod_level_component>(owner).level > 0);

    REQUIRE(held_slices() == before);
}

TEST_CASE(
    "graphics presentation is explicitly installed around shared simulation", "[gfx][presentation]"
) {
    world w;
    REQUIRE(w.try_system<lod_system>() == nullptr);
    REQUIRE(w.try_system<particle_system>() == nullptr);
    w.step();
    CHECK(w.tick_count() == 1);

    install_presentation(w);
    REQUIRE(w.try_system<lod_system>() != nullptr);
    REQUIRE(w.try_system<particle_system>() != nullptr);
    w.step();
    CHECK(w.tick_count() == 2);

    const auto timings  = w.get_system_timings();
    const auto lod      = std::ranges::find(timings, "lod", &system_timing::name);
    const auto grid     = std::ranges::find(timings, "world_grid", &system_timing::name);
    const auto particle = std::ranges::find(timings, "particle", &system_timing::name);
    REQUIRE(lod != timings.end());
    REQUIRE(grid != timings.end());
    REQUIRE(particle != timings.end());
    CHECK(lod->stage == tick_stage::prepare);
    CHECK(lod < grid);
    CHECK(grid < particle);
}

namespace {

class unsupported_presentation_system final {
public:
    static constexpr std::string_view system_name = "unsupported_presentation";

    explicit unsupported_presentation_system(
        world&
    ) {}
    auto update(
        float32
    ) -> void {}
};

}  // namespace

TEST_CASE(
    "graphics presentation preserves dormant model LOD and rejects unknown extensions",
    "[gfx][presentation][dormancy]"
) {
    world w;
    install_presentation(w);
    w.system<lod_system>().set_forced_level(2);
    const entity model = place(w, {400.0F, 0.0F, 0.0F});
    w.step();
    REQUIRE(w.get<lod_level_component>(model).level == 2);

    REQUIRE(w.deactivate(model));
    CHECK(w.registry().dormant(model));
    CHECK_FALSE(w.has<lod_level_component>(model));
    w.step();
    REQUIRE(w.reactivate(model));
    CHECK(w.get<lod_level_component>(model).level == 2);
    w.step();
    CHECK(w.get<lod_level_component>(model).level == 2);

    w.add_system<unsupported_presentation_system>(tick_stage::shown);
    const auto rejected = w.deactivate(model);
    REQUIRE_FALSE(rejected);
    CHECK(rejected.error() == world_dormancy_error::unsupported_system);
    CHECK(w.registry().alive(model));
}

TEST_CASE(
    "fog hides every column the visible shell leaves out", "[lod][residency]"
) {
    for (const auto& preset : quality_presets) {
        const auto& visible = preset.shells.visible;
        const float32 fog   = fog_far_share * static_cast<float32>(visible.radius);
        const int32 beyond  = visible.radius + 2;
        for (int32 z = -beyond; z <= beyond; ++z) {
            for (int32 x = -beyond; x <= beyond; ++x) {
                if (visible.holds_column({x, z})) {
                    continue;
                }
                const auto apart = [](int32 offset) {
                    return static_cast<float32>(std::max(std::abs(offset) - 1, 0));
                };
                CHECK(std::hypot(apart(x), apart(z)) >= fog);
            }
        }
    }
}

TEST_CASE(
    "sun shadows of every preset reach the start of its fog", "[lod][residency]"
) {
    float32 shorter = 0.0F;
    for (const auto& preset : quality_presets) {
        const float32 seen = static_cast<float32>(preset.shells.visible.radius) *
            static_cast<float32>(ecs::chunk::size);
        CHECK(preset.shadow_distance - voxel_ray_fade.x + 0.5F >= preset.fog_near_share * seen);
        CHECK(preset.shadow_distance <= voxel_ray_farthest);
        CHECK(seen > shorter);
        shorter = seen;
    }
}
