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
        for (const std::string_view name : {"p_humanoid", "p_skeleton", "p_sword", "p_shield", "p_bow", "p_arrow", "p_loot_bag"}) {
            assets.load_prefab(std::string{name}, asset::asset_ref{std::format("prefabs/{}.vox", name)});
        }
        for (const game::item_template& kind : items->kinds()) {
            for (const std::string& piece : kind.prefabs) {
                assets.load_prefab(piece, asset::asset_ref{std::format("prefabs/{}.vox", piece)});
            }
        }
        auto loot = game::loot_catalog::load(std::string{VW_ASSET_DIR} + "/data/loot.json", *items);
        REQUIRE(loot.has_value());
        game::install_systems(world, assets, std::move(*items), {}, std::move(*loot));
    }

    [[nodiscard]] auto lying() -> std::vector<game::item> {
        std::vector<game::item> found;
        world.for_each<game::dropped_component>([&](ecs::entity, const game::dropped_component& one) {
            found.push_back(one.get_thing());
        });
        return found;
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

    [[nodiscard]] auto taker(const vec3f& at = {0.0F, 0.0F, 0.0F}) -> ecs::entity {
        const auto fighter = world.system<game::fighter_system>().spawn();
        world.system<game::outfit_system>().grant(fighter);
        world.system<game::control_system>().control_locally(fighter);
        world.system<ecs::transform_system>().modify(fighter).set_position(at);
        return fighter;
    }

    [[nodiscard]] auto bag_of(ecs::entity fighter) -> std::span<const std::optional<game::item>> {
        return world.get<game::inventory_component>(fighter).get_bag();
    }

    [[nodiscard]] auto count_of(ecs::entity fighter, std::string_view id) -> uint32 {
        const auto& items = world.system<game::outfit_system>().catalog();
        uint32 count      = 0;
        for (const auto& one : bag_of(fighter)) {
            if (one && items.kind(one->kind).id == id) {
                count += one->count;
            }
        }
        return count;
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
        const auto landed = drops().drop({40.0F, 200.0F, 24.0F}, probe.front());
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

// см. docs/ENGINE.md#выпадение-с-убитого
TEST_CASE("a slain creature drops what its table gives and only once", "[game][drops][loot]") {
    yard place;
    const auto hero = place.taker();
    game::fighter_recipe sure = game::skeleton_recipe;
    sure.kind                 = "debug";
    const auto bones = place.world.system<game::fighter_system>().spawn(sure);
    place.world.system<ecs::transform_system>().modify(bones).set_position({40.0F, 0.0F, 0.0F});
    CHECK(place.world.get<game::fighter_component>(bones).get_kind() == "debug");

    place.world.update(tick_seconds);
    CHECK(place.lying().empty());

    const auto outcome = place.world.system<game::combat_system>().land({
        .attacker = hero, .target = bones, .action_multiplier = 1000.0F, .point = {40.0F, 14.0F, 0.0F},
        .unarmed = true,
    });
    REQUIRE(outcome.result == game::blow_result::killed);
    place.world.update(tick_seconds);
    place.world.update(tick_seconds);

    const auto fallen = place.lying();
    CHECK(fallen.size() >= 6);
    const auto& items = place.world.system<game::outfit_system>().catalog();
    CHECK(std::ranges::count_if(fallen, [&](const game::item& one) { return items.kind(one.kind).is_worn(); }) == 3);

    place.world.update(tick_seconds);
    place.world.update(tick_seconds);
    CHECK(place.lying().size() == fallen.size());
}

TEST_CASE("a creature with no kind drops nothing", "[game][drops][loot]") {
    yard place;
    const auto hero  = place.taker();
    game::fighter_recipe nameless;
    nameless.side    = game::faction::undead;
    const auto other = place.world.system<game::fighter_system>().spawn(nameless);
    place.world.update(tick_seconds);
    const auto outcome = place.world.system<game::combat_system>().land({
        .attacker = hero, .target = other, .action_multiplier = 1000.0F, .unarmed = true,
    });
    REQUIRE(outcome.result == game::blow_result::killed);
    place.world.update(tick_seconds);
    place.world.update(tick_seconds);
    CHECK(place.lying().empty());
}

// см. docs/ENGINE.md#взаимодействие
TEST_CASE("a thing is offered only when the fighter looks at it or close beside it", "[game][drops]") {
    yard place;
    const auto fighter = place.taker();
    auto& interaction  = place.world.system<game::interaction_system>();
    auto& control      = place.world.system<game::control_system>();
    control.aim_from(fighter, {0.0F, 3.0F, -20.0F});
    CHECK_FALSE(interaction.focus_of(fighter).is_valid());

    const auto at_feet = place.drops().drop({8.0F, 0.0F, 0.0F}, place.thing("helmet_heavy_1"));
    CHECK_FALSE(interaction.focus_of(fighter).is_valid());

    const auto beside = place.drops().drop({6.0F, 0.0F, 30.0F}, place.thing("potion"));
    CHECK(interaction.focus_of(fighter) == beside);

    const auto ahead = place.drops().drop({0.0F, 0.0F, 34.0F}, place.thing("helmet_heavy_1"));
    CHECK(interaction.focus_of(fighter) == ahead);

    const auto beyond = place.drops().drop({0.0F, 0.0F, 200.0F}, place.thing("helmet_heavy_1"));
    place.drops().remove(ahead);
    place.drops().remove(beside);
    CHECK_FALSE(interaction.focus_of(fighter).is_valid());
    CHECK(place.world.has<game::dropped_component>(beyond));
    CHECK(place.world.has<game::dropped_component>(at_feet));

    control.aim_from(fighter, {-12.0F, 3.0F, 0.0F});
    CHECK_FALSE(interaction.focus_of(fighter).is_valid());
    control.aim_from(fighter, {8.0F, 3.0F, -20.0F});
    CHECK(interaction.focus_of(fighter) == at_feet);
}

// см. docs/ENGINE.md#подбор
TEST_CASE("the interact action moves a lying thing into the bag", "[game][drops]") {
    yard place;
    const auto fighter = place.taker();
    place.world.system<game::control_system>().aim_from(fighter, {0.0F, 12.0F, 30.0F});
    const std::array one{place.thing("helmet_heavy_1")};
    const auto helmet       = place.drops().drop({0.0F, 0.0F, 8.0F}, one.front());
    const ecs::entity shown = place.world.get<game::dropped_component>(helmet).get_shown();
    CHECK(place.world.get<game::dropped_component>(helmet).get_thing().kind == one.front().kind);

    place.world.update(0.016F);
    CHECK(place.count_of(fighter, "helmet_heavy_1") == 0);
    REQUIRE(place.world.has<game::dropped_component>(helmet));

    place.world.system<game::control_system>().mapper().key(keyboard::keys::F, true);
    place.world.update(0.016F);
    CHECK(place.count_of(fighter, "helmet_heavy_1") == 1);
    CHECK_FALSE(place.world.has<game::dropped_component>(helmet));
    CHECK_FALSE(place.world.has<ecs::model_component>(shown));
}

TEST_CASE("a full bag leaves what does not fit lying", "[game][drops]") {
    yard place;
    const auto fighter = place.taker();
    auto& outfit       = place.world.system<game::outfit_system>();
    REQUIRE(outfit.give(fighter, place.thing("cloth", 4)) == 4);
    while (place.world.get<game::inventory_component>(fighter).free_slots() > 0) {
        REQUIRE(outfit.give(fighter, place.thing("boots_heavy_1")) == 1);
    }
    const auto rest = place.drops().drop({10.0F, 0.0F, 0.0F}, place.thing("cloth", 9));
    CHECK(place.drops().pick_up(fighter, rest) == 6);
    CHECK(place.count_of(fighter, "cloth") == 10);
    REQUIRE(place.world.has<game::dropped_component>(rest));
    CHECK(place.world.get<game::dropped_component>(rest).get_thing().count == 3);

    const auto helmet = place.drops().drop({-10.0F, 0.0F, 0.0F}, place.thing("helmet_heavy_1"));
    CHECK(place.drops().pick_up(fighter, helmet) == 0);
    CHECK(place.world.has<game::dropped_component>(helmet));
}

TEST_CASE("several things scattered from one point lie each on its own", "[game][drops]") {
    yard place;
    const std::array many{place.thing("helmet_heavy_1"), place.thing("sword_1"), place.thing("cloth", 4)};
    place.drops().scatter({0.0F, 50.0F, 0.0F}, many);

    uint32 lying = 0;
    std::set<uint32> kinds;
    place.world.for_each<game::dropped_component, ecs::rigid_body_component>(
        [&](ecs::entity, const game::dropped_component& one, const ecs::rigid_body_component& body) {
            ++lying;
            kinds.insert(one.get_thing().kind);
            const vec3f toss = body.get_velocity();
            CHECK(toss.y > 0.0F);
            CHECK(std::hypot(toss.x, toss.z) > 1.0F);
        }
    );
    CHECK(lying == 3);
    CHECK(kinds.size() == 3);
}

// см. docs/ui.md#подсказка-подбора
TEST_CASE("the pickup hint shows the card of the thing and whether it fits", "[game][drops]") {
    yard place;
    const auto fighter = place.taker();
    place.world.system<game::control_system>().aim_from(fighter, {0.0F, 3.0F, -20.0F});
    CHECK_FALSE(game::read_pickup_hint(place.world, fighter).shown);

    game::item rare = place.thing("helmet_heavy_1");
    rare.rarity     = game::item_rarity::rare;
    rare.armor      = 7.0F;
    const auto helmet = place.drops().drop({0.0F, 0.0F, 25.0F}, rare);
    CHECK(place.world.get<game::dropped_component>(helmet).get_rarity() == game::item_rarity::rare);
    const auto hint = game::read_pickup_hint(place.world, fighter);
    REQUIRE(hint.shown);
    REQUIRE(hint.thing.kind != nullptr);
    CHECK(hint.thing.kind->id == "helmet_heavy_1");
    CHECK(hint.thing.made.rarity == game::item_rarity::rare);
    CHECK(hint.fits);

    std::vector<game::card_line> card;
    game::item_card_lines({}, hint.thing, hint.cls, card);
    REQUIRE(card.size() >= 3);
    CHECK(card.front().text == "item.helmet_heavy_1");
    CHECK(card.front().fill.value == game::tint_of(game::item_rarity::rare).value);
    CHECK(std::ranges::any_of(card, [](const game::card_line& line) { return line.text == "stat.armor 7"; }));

    auto& outfit = place.world.system<game::outfit_system>();
    while (place.world.get<game::inventory_component>(fighter).free_slots() > 0) {
        REQUIRE(outfit.give(fighter, place.thing("boots_heavy_1")) == 1);
    }
    CHECK_FALSE(game::read_pickup_hint(place.world, fighter).fits);
}

// см. docs/ENGINE.md#свечение-редкости
TEST_CASE("the effects file has a glow for each rarity above common", "[game][drops]") {
    yard place;
    const auto effects =
        game::vfx_catalog::load(std::string{VW_ASSET_DIR} + "/data/vfx.json", place.world.voxel_types());
    REQUIRE(effects.has_value());
    CHECK(effects->find("loot_glow_uncommon").has_value());
    CHECK(effects->find("loot_glow_rare").has_value());
}

// см. docs/ENGINE.md#вещь-на-земле
TEST_CASE("a tossed thing lands, slows on the ground and comes to rest", "[game][drops]") {
    field place;
    const std::array one{place.thing("helmet_heavy_1")};
    const auto helmet = place.drops().drop({40.0F, 200.0F, 24.0F}, one.front(), {120.0F, 40.0F, 0.0F});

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
    const auto lower = place.drops().drop({40.0F, 200.0F, 24.0F}, one.front());
    place.run_for(2.0F);
    REQUIRE(place.body_of(lower).is_grounded());
    const vec3f ground = place.place_of(lower);

    const auto upper = place.drops().drop({40.0F, 200.0F, 24.0F}, one.front());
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

// см. docs/ENGINE.md#неустойчивая-стопка
TEST_CASE("a large thing slides off a support much smaller than itself", "[game][drops]") {
    field place;
    const auto small = place.drops().drop({40.0F, 200.0F, 24.0F}, place.thing("potion"));
    place.run_for(2.0F);
    REQUIRE(place.body_of(small).is_grounded());
    const vec3f ground = place.place_of(small);

    const auto large = place.drops().drop({40.0F, 200.0F, 24.0F}, place.thing("chestplate_heavy_1"));
    place.run_for(5.0F);
    REQUIRE(place.body_of(large).is_grounded());
    CHECK(place.place_of(large).y == Catch::Approx(ground.y).margin(0.5F));
    CHECK(place.place_of(small).x == Catch::Approx(ground.x).margin(0.01F));

    const vec3f settled = place.place_of(large);
    place.run_for(1.0F);
    CHECK(place.place_of(large).x == Catch::Approx(settled.x).margin(0.001F));

    const auto upper = place.drops().drop(settled + vec3f{0.0F, 80.0F, 0.0F}, place.thing("potion"));
    place.run_for(3.0F);
    REQUIRE(place.body_of(upper).is_grounded());
    CHECK(place.place_of(upper).y > ground.y + 2.0F);
}

// см. docs/ENGINE.md#вещи-под-ногами
TEST_CASE("a body walking through a lying thing knocks it aside and one standing does not", "[game][drops]") {
    field place;
    const auto lying = place.drops().drop({40.0F, 200.0F, 24.0F}, place.thing("helmet_heavy_1"));
    place.run_for(2.0F);
    REQUIRE(place.body_of(lying).is_grounded());
    const vec3f rested = place.place_of(lying);

    const auto walker = place.world.create()
        .with<ecs::hierarchy_component>()
        .with<ecs::transform_component>()
        .with<ecs::spatial_component>()
        .with<ecs::rigid_body_component>()
        .with<ecs::box_collider_component>()
        .with<ecs::character_controller_component>()
        .get_entity();
    place.world.system<ecs::spatial_system>().modify(walker).set_layer(ecs::spatial_layer::character);
    auto& physics = place.world.system<ecs::physics_system>();
    physics.modify_collider(walker).set_extents({10.0F, 27.0F, 10.0F}).set_offset({0.0F, 13.5F, 0.0F});
    place.world.system<ecs::transform_system>().modify(walker).set_position(rested - vec3f{4.0F, 0.0F, 0.0F});

    place.run_for(0.5F);
    CHECK(place.place_of(lying).x == Catch::Approx(rested.x).margin(0.01F));

    place.world.system<ecs::transform_system>().modify(walker).set_position(rested - vec3f{4.0F, 0.0F, 0.0F});
    physics.modify(walker).set_velocity({60.0F, 0.0F, 0.0F});
    place.tick();
    CHECK(place.body_of(lying).get_velocity().x > 20.0F);
    place.run_for(2.0F);
    CHECK(place.place_of(lying).x > rested.x + 3.0F);
    CHECK(place.body_of(lying).is_grounded());
}

// см. docs/ENGINE.md#вещи-под-ногами
TEST_CASE("a body rushing through a lying thing knocks it no harder than the cap", "[game][drops]") {
    field place;
    const auto lying = place.drops().drop({40.0F, 200.0F, 24.0F}, place.thing("helmet_heavy_1"));
    place.run_for(2.0F);
    REQUIRE(place.body_of(lying).is_grounded());
    const vec3f rested = place.place_of(lying);

    const auto rusher = place.world.create()
        .with<ecs::hierarchy_component>()
        .with<ecs::transform_component>()
        .with<ecs::spatial_component>()
        .with<ecs::rigid_body_component>()
        .with<ecs::box_collider_component>()
        .with<ecs::character_controller_component>()
        .get_entity();
    place.world.system<ecs::spatial_system>().modify(rusher).set_layer(ecs::spatial_layer::character);
    auto& physics = place.world.system<ecs::physics_system>();
    physics.modify_collider(rusher).set_extents({10.0F, 27.0F, 10.0F}).set_offset({0.0F, 13.5F, 0.0F});
    place.world.system<ecs::transform_system>().modify(rusher).set_position(rested - vec3f{4.0F, 0.0F, 0.0F});
    physics.modify(rusher).set_velocity({600.0F, 0.0F, 0.0F});
    place.tick();

    const vec3f kicked = place.body_of(lying).get_velocity();
    CHECK(kicked.x > 20.0F);
    CHECK(std::sqrt((kicked.x * kicked.x) + (kicked.z * kicked.z)) <= place.drops().tuning().kick_most_speed + 0.5F);
}

TEST_CASE("a dropped thing faces one of four quarter turns", "[game][drops]") {
    yard place;
    const std::array one{place.thing("sword_1")};
    std::set<int32> seen;
    for (uint32 made = 0; made < 40; ++made) {
        const auto dropped      = place.drops().drop({0.0F, 50.0F, 0.0F}, one.front());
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
TEST_CASE("a thing lies as its own model, and what has none as the loot bag", "[game][drops]") {
    yard place;
    const auto helmet = place.drops().drop({0.0F, 50.0F, 0.0F}, place.thing("helmet_heavy_1"));
    REQUIRE(helmet.is_valid());
    CHECK(place.model_of(helmet) == place.assets.get_model("p_helmet_heavy_1", "root").get());

    const auto sword = place.drops().drop({20.0F, 50.0F, 0.0F}, place.thing("sword_1"));
    CHECK(place.model_of(sword) == place.assets.get_model("p_sword", "root").get());

    const auto cloth = place.drops().drop({40.0F, 50.0F, 0.0F}, place.thing("cloth", 7));
    CHECK(place.world.get<game::dropped_component>(cloth).get_thing().count == 7);
    CHECK(place.model_of(cloth) == place.assets.get_model("p_loot_bag", "root").get());

    const auto sheaf = place.drops().drop({60.0F, 50.0F, 0.0F}, place.thing("arrows", 12));
    CHECK(place.model_of(sheaf) == place.assets.get_model("p_arrow", "root").get());

    CHECK_FALSE(place.drops().drop({0.0F, 0.0F, 0.0F}, place.thing("cloth", 0)).is_valid());
}

TEST_CASE("a dropped thing rests its model on the ground point and meets only other things", "[game][drops]") {
    yard place;
    for (const std::string_view id : {"sword_1", "helmet_heavy_1", "backpack_1", "chestplate_heavy_1"}) {
        INFO(id);
        const std::array one{place.thing(id)};
        const auto dropped = place.drops().drop({10.0F, 30.0F, -5.0F}, one.front(), {0.0F, 20.0F, 0.0F});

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
    const auto dropped      = place.drops().drop({0.0F, 50.0F, 0.0F}, one.front());
    const ecs::entity shown = place.world.get<game::dropped_component>(dropped).get_shown();
    place.drops().remove(dropped);
    CHECK_FALSE(place.world.has<game::dropped_component>(dropped));
    CHECK_FALSE(place.world.has<ecs::model_component>(shown));
}
