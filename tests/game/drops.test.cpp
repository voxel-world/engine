#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

import std;

import vw.core;
import vw.asset;
import vw.ecs;
import vw.world;
import vw.game;

using namespace vw;

namespace {

struct yard {
    job_system jobs;
    ecs::world world;
    asset::vox_parser_plain parser;
    asset::model_library library{
        world.resource<asset::model_registry>(), world.voxel_types(), VW_ASSET_DIR
    };
    asset::asset_storage assets{parser, library};

    yard() {
        auto items = game::item_catalog::load(std::string{VW_ASSET_DIR} + "/data/items.json");
        REQUIRE(items.has_value());
        for (const std::string_view name : {"p_humanoid", "p_sword", "p_shield", "p_bow", "p_arrow", "p_loot_bag"}) {
            assets.load_prefab(std::string{name}, asset::asset_ref{std::format("prefabs/{}.vox", name)});
        }
        for (const game::item_template& kind : items->kinds()) {
            for (const std::string& piece : kind.prefabs) {
                assets.load_prefab(piece, asset::asset_ref{std::format("prefabs/{}.vox", piece)});
            }
        }
        game::install_systems(world, assets, std::move(*items));
    }

    [[nodiscard]] auto drops() -> game::drop_system& {
        return world.system<game::drop_system>();
    }

    [[nodiscard]] auto thing(std::string_view id, uint32 count = 1) -> game::item {
        const auto& items = world.system<game::outfit_system>().catalog();
        game::item made   = items.plain(*items.find(id));
        made.count        = count;
        return made;
    }

    [[nodiscard]] auto model_of(ecs::entity dropped) -> const asset::model* {
        const ecs::entity shown = world.get<game::dropped_component>(dropped).get_shown();
        return world.get<ecs::model_component>(shown).get_model().get();
    }
};

constexpr float32 tick_seconds = 0.016F;

struct field : yard {
    field() {
        auto& models = world.resource<asset::model_registry>();
        auto& grid   = world.system<ecs::world_grid_system>();

        ecs::perlin_terrain_generator::params terrain{};
        terrain.world_bottom_y = -192;
        terrain.island         = false;

        ecs::plains_biome level{};
        level.height   = 0.0F;
        terrain.biomes = {level};

        grid.set_grid(std::make_unique<ecs::world_grid>(world, 8));
        grid.set_loader(
            std::make_unique<ecs::chunk_loader>(
                std::make_unique<ecs::perlin_terrain_generator>(
                    models.get_identity_pool(), models.get_page_pool(), terrain
                ),
                jobs
            )
        );
        const auto viewer = world.create()
                                .with<ecs::transform_component>()
                                .with<ecs::world_view_component>()
                                .get_entity();
        grid.modify_view(viewer).set_view_distance(2);

        const std::array probe{thing("helmet_heavy_1")};
        const auto landed = drops().drop({40.0F, 200.0F, 24.0F}, probe);
        for (int32 frame = 0; frame < 20000 && !body_of(landed).is_grounded(); ++frame) {
            tick();
            std::this_thread::sleep_for(std::chrono::milliseconds(1));
        }
        REQUIRE(body_of(landed).is_grounded());
        drops().remove(landed);
        tick();
    }

    auto tick() -> void {
        world.update(tick_seconds);
        world.clear_changed();
    }

    auto run_for(float32 seconds) -> void {
        for (float32 elapsed = 0.0F; elapsed < seconds; elapsed += tick_seconds) {
            tick();
        }
    }

    [[nodiscard]] auto place_of(ecs::entity dropped) -> vec3f {
        return world.get<ecs::transform_component>(dropped).get_position();
    }

    [[nodiscard]] auto body_of(ecs::entity dropped) -> const ecs::rigid_body_component& {
        return world.get<ecs::rigid_body_component>(dropped);
    }
};

}  // namespace

// см. docs/ENGINE.md#вещь-на-земле
TEST_CASE("a tossed thing lands, slows on the ground and comes to rest", "[game][drops]") {
    field place;
    const std::array one{place.thing("helmet_heavy_1")};
    const auto helmet = place.drops().drop({40.0F, 200.0F, 24.0F}, one, {120.0F, 40.0F, 0.0F});

    place.run_for(4.0F);
    REQUIRE(place.body_of(helmet).is_grounded());
    const vec3f rested = place.place_of(helmet);
    CHECK(rested.x > 60.0F);
    CHECK(place.body_of(helmet).get_velocity().x == Catch::Approx(0.0F).margin(0.001F));

    place.run_for(1.0F);
    CHECK(place.place_of(helmet).x == Catch::Approx(rested.x).margin(0.001F));
    CHECK(place.place_of(helmet).z == Catch::Approx(rested.z).margin(0.001F));
}

TEST_CASE("a thing dropped onto another comes to lie on top of it", "[game][drops]") {
    field place;
    const std::array one{place.thing("chestplate_heavy_1")};
    const auto lower = place.drops().drop({40.0F, 200.0F, 24.0F}, one);
    place.run_for(2.0F);
    REQUIRE(place.body_of(lower).is_grounded());
    const vec3f ground = place.place_of(lower);

    const auto upper = place.drops().drop({40.0F, 200.0F, 24.0F}, one);
    place.run_for(3.0F);
    REQUIRE(place.body_of(upper).is_grounded());

    const float32 height = place.world.get<ecs::box_collider_component>(lower).get_extents().y;
    CHECK(place.place_of(lower).y == Catch::Approx(ground.y).margin(0.01F));
    CHECK(place.place_of(upper).y == Catch::Approx(ground.y + height).margin(0.5F));
    CHECK(place.place_of(upper).x == Catch::Approx(40.0F).margin(0.01F));
    CHECK(place.place_of(upper).z == Catch::Approx(24.0F).margin(0.01F));

    const vec3f settled = place.place_of(upper);
    place.run_for(1.0F);
    CHECK(place.place_of(upper).y == Catch::Approx(settled.y).margin(0.01F));
}

TEST_CASE("a dropped thing faces one of four quarter turns", "[game][drops]") {
    yard place;
    const std::array one{place.thing("sword_1")};
    std::set<int32> seen;
    for (uint32 made = 0; made < 40; ++made) {
        const auto dropped      = place.drops().drop({0.0F, 50.0F, 0.0F}, one);
        const ecs::entity shown = place.world.get<game::dropped_component>(dropped).get_shown();
        const mat4f turned      =
            math::rotation_matrix(place.world.get<ecs::transform_component>(shown).get_rotation());
        const vec3f blade = turned * vec3f{0.0F, 1.0F, 0.0F};
        CHECK(std::abs(blade.y) < 0.01F);
        seen.insert((static_cast<int32>(std::lround(blade.x)) * 2) + static_cast<int32>(std::lround(blade.z)));
        const auto& box = place.world.get<ecs::box_collider_component>(dropped).get_extents();
        CHECK(std::max(box.x, box.z) == Catch::Approx(27.0F).margin(0.1F));
        place.drops().remove(dropped);
    }
    CHECK(seen.size() == 4);
}

// см. docs/ENGINE.md#вещь-в-мире
TEST_CASE("one thing lies as its own model and several lie as a bag", "[game][drops]") {
    yard place;
    const std::array one{place.thing("helmet_heavy_1")};
    const auto helmet = place.drops().drop({0.0F, 50.0F, 0.0F}, one);
    REQUIRE(helmet.is_valid());
    const auto& lying = place.world.get<game::dropped_component>(helmet);
    REQUIRE(lying.get_things().size() == 1);
    CHECK_FALSE(lying.is_bag());
    CHECK(place.model_of(helmet) == place.assets.get_model("p_helmet_heavy_1", "root").get());

    const std::array held{place.thing("sword_1")};
    const auto sword = place.drops().drop({20.0F, 50.0F, 0.0F}, held);
    CHECK(place.model_of(sword) == place.assets.get_model("p_sword", "root").get());

    const std::array many{place.thing("helmet_heavy_1"), place.thing("sword_1"), place.thing("cloth", 4)};
    const auto bag = place.drops().drop({40.0F, 50.0F, 0.0F}, many);
    CHECK(place.world.get<game::dropped_component>(bag).is_bag());
    CHECK(place.world.get<game::dropped_component>(bag).get_things().size() == 3);
    CHECK(place.model_of(bag) == place.assets.get_model("p_loot_bag", "root").get());

    CHECK_FALSE(place.drops().drop({0.0F, 0.0F, 0.0F}, std::span<const game::item>{}).is_valid());
}

TEST_CASE("what stacks lies as a bag even alone, and arrows as an arrow", "[game][drops]") {
    yard place;
    const std::array cloth{place.thing("cloth", 7)};
    const auto heap = place.drops().drop({0.0F, 50.0F, 0.0F}, cloth);
    CHECK(place.world.get<game::dropped_component>(heap).is_bag());
    CHECK(place.world.get<game::dropped_component>(heap).get_things().front().count == 7);

    const std::array arrows{place.thing("arrows", 12)};
    const auto sheaf = place.drops().drop({20.0F, 50.0F, 0.0F}, arrows);
    CHECK_FALSE(place.world.get<game::dropped_component>(sheaf).is_bag());
    CHECK(place.model_of(sheaf) == place.assets.get_model("p_arrow", "root").get());
}

TEST_CASE("a dropped thing rests its model on the ground point and meets only other things", "[game][drops]") {
    yard place;
    for (const std::string_view id : {"sword_1", "helmet_heavy_1", "backpack_1", "chestplate_heavy_1"}) {
        INFO(id);
        const std::array one{place.thing(id)};
        const auto dropped = place.drops().drop({10.0F, 30.0F, -5.0F}, one, {0.0F, 20.0F, 0.0F});

        const auto& box = place.world.get<ecs::box_collider_component>(dropped);
        CHECK_FALSE(box.is_passable());
        CHECK(box.get_collides_with() == ecs::spatial_layer::prop);
        CHECK(box.get_offset().y == Catch::Approx(box.get_extents().y * 0.5F));
        CHECK(place.world.get<ecs::rigid_body_component>(dropped).get_velocity().y == Catch::Approx(20.0F));

        place.world.system<ecs::transform_system>().update(0.0F);
        const ecs::entity shown = place.world.get<game::dropped_component>(dropped).get_shown();
        const auto& placed      = place.world.get<ecs::transform_component>(shown);
        const auto& model       = place.world.get<ecs::model_component>(shown);
        const vec3i size        = model.get_model()->size();
        const mat4f whole       = ecs::model_matrix(placed, model);
        float32 lowest          = 1.0e9F;
        vec3f middle{0.0F, 0.0F, 0.0F};
        for (uint32 corner = 0; corner < 8; ++corner) {
            const vec3f at = whole * vec3f{
                (corner & 1U) != 0 ? static_cast<float32>(size.x) : 0.0F,
                (corner & 2U) != 0 ? static_cast<float32>(size.y) : 0.0F,
                (corner & 4U) != 0 ? static_cast<float32>(size.z) : 0.0F,
            };
            lowest = std::min(lowest, at.y);
            middle = middle + (at * 0.125F);
        }
        CHECK(lowest == Catch::Approx(30.0F).margin(0.2F));
        CHECK(middle.x == Catch::Approx(10.0F).margin(0.2F));
        CHECK(middle.z == Catch::Approx(-5.0F).margin(0.2F));
    }
}

TEST_CASE("a removed drop leaves nothing behind", "[game][drops]") {
    yard place;
    const std::array one{place.thing("helmet_heavy_1")};
    const auto dropped      = place.drops().drop({0.0F, 50.0F, 0.0F}, one);
    const ecs::entity shown = place.world.get<game::dropped_component>(dropped).get_shown();
    place.drops().remove(dropped);
    CHECK_FALSE(place.world.has<game::dropped_component>(dropped));
    CHECK_FALSE(place.world.has<ecs::model_component>(shown));
}
