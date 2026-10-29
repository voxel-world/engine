#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

import std;

import vw.core;
import vw.asset;
import vw.ecs;
import vw.world;
import vw.game;

using namespace vw;
using keyboard::keys;

namespace {

auto classes_of_game() -> const game::class_catalog& {
    static const game::class_catalog loaded = [] {
        auto read = game::class_catalog::load(std::string{VW_ASSET_DIR} + "/data/classes.json");
        REQUIRE(read.has_value());
        return std::move(*read);
    }();
    return loaded;
}

auto class_named(std::string_view id) -> game::class_kind {
    const auto found = classes_of_game().find(id);
    REQUIRE(found.has_value());
    return *found;
}

constexpr int32 units_per_voxel = 8;
constexpr float32 tick_seconds  = 1.0F / 60.0F;

struct archer {
    job_system jobs;
    ecs::world world;
    asset::vox_parser_plain parser;
    asset::model_library library{
        world.resource<asset::model_registry>(), world.voxel_types(), VW_ASSET_DIR
    };
    asset::asset_storage assets{parser, library};
    ecs::entity player;

    explicit archer(bool with_bag = false) {
        assets.load_prefab("p_humanoid", asset::asset_ref{"prefabs/p_humanoid.vox"});
        assets.load_prefab("p_sword", asset::asset_ref{"prefabs/p_sword.vox"});
        assets.load_prefab("p_shield", asset::asset_ref{"prefabs/p_shield.vox"});
        assets.load_prefab("p_bow", asset::asset_ref{"prefabs/p_bow.vox"});
        assets.load_prefab("p_arrow", asset::asset_ref{"prefabs/p_arrow.vox"});
        if (with_bag) {
            auto items = game::item_catalog::load(std::string{VW_ASSET_DIR} + "/data/items.json");
            REQUIRE(items.has_value());
            for (const game::item_template& kind : items->kinds()) {
                for (const std::string& piece : kind.looks.prefabs) {
                    assets.load_prefab(piece, asset::asset_ref{std::format("prefabs/{}.vox", piece)});
                }
            }
            game::install_systems(world, assets, std::move(*items), {}, {}, classes_of_game());
        } else {
            game::install_systems(world, assets, {}, {}, {}, classes_of_game());
        }
        start_streaming_();

        player = world.system<game::fighter_system>().spawn();
        world.system<ecs::world_grid_system>().modify_view(player).set_view_distance(2);
        world.system<game::control_system>().control_locally(player);
        world.system<game::surface_placement_system>().place(player, {40.0F, 24.0F}, 1.0F);

        settle_();
        if (with_bag) {
            world.system<game::outfit_system>().grant(player);
            world.system<game::fighter_system>().become(player, class_named("archer"));
        } else {
            world.system<game::fighter_system>().arm(player, game::loadout::bow);
        }
        run_for(0.2F);
    }

    [[nodiscard]] auto arrows() -> uint32 {
        auto& outfit = world.system<game::outfit_system>();
        return outfit.count_of(player, *world.system<game::item_system>().catalog().arrow_kind());
    }

    auto keep_arrows(uint32 count) -> void {
        auto& outfit = world.system<game::outfit_system>();
        const auto& items = world.system<game::item_system>().catalog();
        const uint32 kind = *items.arrow_kind();
        if (arrows() < count) {
            game::item more = items.plain(kind);
            more.count      = count - arrows();
            REQUIRE(outfit.give(player, more) == more.count);
            return;
        }
        REQUIRE(outfit.spend(player, kind, arrows() - count));
    }

    auto tick() -> void {
        world.step();
        world.clear_changed();
    }

    auto run_for(float32 seconds) -> void {
        for (float32 elapsed = 0.0F; elapsed < seconds; elapsed += tick_seconds) {
            tick();
        }
    }

    auto tap(keys key) -> void {
        mapper().key(key, true);
        tick();
        mapper().key(key, false);
        tick();
    }

    auto pull(bool down) -> void {
        mapper().button(mouse::buttons::LEFT, down);
    }

    [[nodiscard]] auto mapper() -> game::input_mapper& {
        return world.system<game::control_system>().mapper();
    }

    [[nodiscard]] auto state() const -> game::fighter_view {
        return game::fighter_view{world, player};
    }

    [[nodiscard]] auto shots() -> game::projectile_system& {
        return world.system<game::projectile_system>();
    }

    [[nodiscard]] auto action_state() const -> const std::string& {
        return world.get<ecs::animation_fsm_component>(player).get_machine(1).get_current_state();
    }

    [[nodiscard]] auto wait_for_arrow(float32 at_most_seconds) -> float32 {
        float32 waited = 0.0F;
        while (state().bow().get_arrows_loosed() == 0 && waited < at_most_seconds) {
            tick();
            waited += tick_seconds;
        }
        return waited;
    }

    [[nodiscard]] auto flying_velocity() -> std::optional<vec3f> {
        std::optional<vec3f> found;
        world.for_each<game::projectile_component>(
            [&](ecs::entity, const game::projectile_component& shot) {
                if (!shot.is_stuck()) {
                    found = shot.get_velocity();
                }
            }
        );
        return found;
    }

private:
    auto settle_() -> void {
        auto& placement = world.system<game::surface_placement_system>();
        for (int32 frame = 0; frame < 4000 && placement.is_waiting(player); ++frame) {
            tick();
            std::this_thread::sleep_for(std::chrono::milliseconds(1));
        }
        const auto& streaming = world.system<ecs::world_grid_system>();
        for (int32 frame = 0; frame < 20000 && streaming.get_stats().pending_count > 0; ++frame) {
            tick();
            std::this_thread::sleep_for(std::chrono::milliseconds(1));
        }
        const auto grounded = [&] {
            return world.get<ecs::rigid_body_component>(player).is_grounded();
        };
        for (float32 waited = 0.0F; waited < 3.0F && !grounded(); waited += tick_seconds) {
            tick();
        }
        run_for(0.1F);
    }

    auto start_streaming_() -> void {
        auto& models = world.resource<asset::model_registry>();
        auto& grid   = world.system<ecs::world_grid_system>();

        ecs::perlin_terrain_generator::params terrain{};
        terrain.world_bottom_y = -192;
        terrain.island         = false;

        ecs::plains_biome level{};
        level.height   = 0.0F;
        terrain.biomes = {level};

        grid.set_grid(std::make_unique<ecs::world_grid>(world, units_per_voxel));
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
    }
};

auto pose_lowest_point(const archer& a) -> float32 {
    float32 lowest = std::numeric_limits<float32>::max();
    for (const ecs::entity part : a.state().rig().get_parts()) {
        if (!part.is_valid() || !a.world.has<ecs::model_component>(part)) {
            continue;
        }
        const auto& model = a.world.get<ecs::model_component>(part).get_model();
        if (!model) {
            continue;
        }
        const float32 unit = static_cast<float32>(model->world_units_per_voxel());
        const vec3i size   = model->size();
        const vec3f low    = model->pivot() * -unit;
        const vec3f high   = vec3f{static_cast<float32>(size.x), static_cast<float32>(size.y),
                                   static_cast<float32>(size.z)} * unit + low;
        const mat4f placed = a.world.get<ecs::transform_component>(part).get_world_matrix();
        for (const float32 x : {low.x, high.x}) {
            for (const float32 y : {low.y, high.y}) {
                for (const float32 z : {low.z, high.z}) {
                    lowest = std::min(lowest, (placed * vec3f{x, y, z}).y);
                }
            }
        }
    }
    return lowest - a.world.get<ecs::transform_component>(a.player).get_position().y;
}

}  // namespace

// см. docs/ENGINE.md#высота-переката
TEST_CASE("a roll from a stand and from a run keeps the body at the ground", "[game][dodge]") {
    for (const bool running : {false, true}) {
        archer a{true};
        if (running) {
            a.mapper().key(keys::W, true);
            a.run_for(0.5F);
        }
        a.mapper().key(keys::LEFT_CONTROL, true);
        a.tick();
        a.mapper().key(keys::LEFT_CONTROL, false);
        REQUIRE(a.state().dodge().is_rolling());

        float32 lowest  = std::numeric_limits<float32>::max();
        float32 highest = std::numeric_limits<float32>::lowest();
        while (a.state().dodge().is_dodging()) {
            a.tick();
            lowest  = std::min(lowest, pose_lowest_point(a));
            highest = std::max(highest, pose_lowest_point(a));
        }
        a.mapper().key(keys::W, false);
        INFO("running " << running << ": " << lowest << " .. " << highest);
        CHECK(lowest > -1.5F);
        CHECK(lowest < 0.5F);
        CHECK(highest < 5.0F);
    }
}

TEST_CASE("the backstep keeps the body at the ground and lifts it no higher than its hop", "[game][ability]") {
    archer a{true};
    a.tap(keys::R);
    for (int32 tick = 0; tick < 60 && a.state().bow().get_ability() != game::bow_ability::backstep; ++tick) {
        a.tick();
    }
    REQUIRE(a.state().bow().get_ability() == game::bow_ability::backstep);

    float32 lowest  = std::numeric_limits<float32>::max();
    float32 highest = std::numeric_limits<float32>::lowest();
    while (a.state().bow().get_ability() == game::bow_ability::backstep) {
        a.tick();
        lowest  = std::min(lowest, pose_lowest_point(a));
        highest = std::max(highest, pose_lowest_point(a));
    }
    INFO(lowest << " .. " << highest);
    CHECK(lowest > -1.5F);
    CHECK(lowest < 0.5F);
    CHECK(highest < a.world.system<game::dodge_system>().tuning().backstep_hop_height + 1.0F);
}

TEST_CASE("the bow and the sword with the shield take each other's place", "[game][bow]") {
    archer a;
    REQUIRE(a.state().hands().has_bow());
    REQUIRE(a.state().kit().get_loadout() == game::loadout::bow);
    REQUIRE_FALSE(a.state().hands().has_weapon());

    a.world.system<game::fighter_system>().arm(a.player, game::loadout::melee);
    REQUIRE(a.state().kit().get_loadout() == game::loadout::melee);
    REQUIRE(a.state().hands().has_weapon());
    REQUIRE(a.state().hands().has_shield());
    REQUIRE_FALSE(a.state().hands().has_bow());

    a.world.system<game::fighter_system>().arm(a.player, game::loadout::bow);
    REQUIRE(a.state().hands().has_bow());
    REQUIRE_FALSE(a.state().hands().has_weapon());
    REQUIRE_FALSE(a.state().hands().has_shield());

    a.world.system<game::fighter_system>().arm(a.player, game::loadout::unarmed);
    REQUIRE(a.state().kit().get_loadout() == game::loadout::unarmed);
    REQUIRE_FALSE(a.state().hands().has_bow());
}

TEST_CASE("the drawn bow tells a shot, and only the held draw tells it is about to fly", "[game][bow]") {
    archer a;
    const auto tell = [&] { return a.world.get<game::combat_tell_component>(a.player); };
    REQUIRE(tell().kind == game::threat_kind::none);

    a.pull(true);
    a.run_for(0.2F);
    REQUIRE(tell().kind == game::threat_kind::shot);
    REQUIRE_FALSE(tell().imminent);
    const uint32 first = tell().id;

    a.run_for(1.0F);
    REQUIRE(tell().imminent);
    a.pull(false);
    REQUIRE(a.wait_for_arrow(1.0F) < 1.0F);
    a.run_for(1.5F);
    REQUIRE(tell().kind == game::threat_kind::none);

    a.pull(true);
    a.run_for(0.2F);
    REQUIRE(tell().id != first);

    a.world.system<game::fighter_system>().arm(a.player, game::loadout::unarmed);
    REQUIRE(tell().kind == game::threat_kind::none);
}

TEST_CASE("a held pull draws the bow to the full and the arrow leaves on release", "[game][bow]") {
    archer a;

    a.pull(true);
    a.run_for(0.2F);
    REQUIRE(a.state().bow().get_bow_phase() == game::bow_phase::drawing);
    REQUIRE(a.state().bow().has_nocked_arrow());
    REQUIRE(a.state().bow().get_draw_share() > 0.1F);
    REQUIRE(a.state().bow().get_draw_share() < 0.5F);
    REQUIRE(a.action_state() == "bow_draw");

    a.run_for(1.0F);
    REQUIRE(a.state().bow().get_bow_phase() == game::bow_phase::holding);
    REQUIRE(a.state().bow().get_draw_share() == Catch::Approx(1.0F));
    REQUIRE(a.action_state() == "bow_hold");
    REQUIRE(a.state().bow().get_arrows_loosed() == 0);

    a.pull(false);
    a.tick();
    REQUIRE(a.state().bow().get_bow_phase() == game::bow_phase::releasing);
    REQUIRE(a.state().bow().get_arrows_loosed() == 0);

    REQUIRE(a.wait_for_arrow(1.0F) < 1.0F);
    REQUIRE(a.state().bow().get_arrows_loosed() == 1);
    REQUIRE(a.shots().get_launched_count() == 1);
    REQUIRE_FALSE(a.state().bow().has_nocked_arrow());
    REQUIRE(a.state().bow().get_shot_power() == Catch::Approx(1.0F));

    a.run_for(1.5F);
    REQUIRE(a.state().bow().get_bow_phase() == game::bow_phase::rest);
    REQUIRE(a.action_state() == "none");
    REQUIRE(a.state().bow().get_arrows_loosed() == 1);
}

TEST_CASE("a quick click still draws a little before the arrow goes, and goes weaker", "[game][bow]") {
    archer a;
    const game::fighter_tuning tuning{a.world};

    a.pull(true);
    a.tick();
    a.pull(false);
    a.run_for(tuning.bow().bow_quick_draw_seconds * 0.6F);
    REQUIRE(a.state().bow().get_bow_phase() == game::bow_phase::drawing);
    REQUIRE(a.state().bow().get_arrows_loosed() == 0);

    REQUIRE(a.wait_for_arrow(1.0F) < 1.0F);
    const float32 weakest = tuning.bow().bow_quick_draw_seconds / tuning.bow().bow_full_draw_seconds;
    REQUIRE(a.state().bow().get_shot_power() >= weakest);
    REQUIRE(a.state().bow().get_shot_power() < weakest + 0.1F);

    a.tick();
    const auto quick = a.flying_velocity();
    REQUIRE(quick.has_value());
    REQUIRE(math::length(*quick) == Catch::Approx(tuning.bow().bow_quick_arrow_speed).epsilon(0.08));
}

TEST_CASE("a full draw sends the arrow faster and along the look", "[game][bow]") {
    archer a;
    const game::fighter_tuning tuning{a.world};

    a.pull(true);
    a.run_for(1.2F);
    a.pull(false);
    REQUIRE(a.wait_for_arrow(1.0F) < 1.0F);
    a.tick();

    const auto full = a.flying_velocity();
    REQUIRE(full.has_value());
    REQUIRE(math::length(*full) == Catch::Approx(tuning.bow().bow_full_arrow_speed).epsilon(0.03));

    const vec3f look =
        a.world.get<game::control_component>(a.player).get_frame().look_direction();
    REQUIRE(math::dot(math::normalize(*full), look) > 0.9F);
}

TEST_CASE("the next arrow can be drawn before the release has played out", "[game][bow]") {
    archer a;

    a.pull(true);
    a.tick();
    a.pull(false);
    REQUIRE(a.wait_for_arrow(1.0F) < 1.0F);

    float32 waited = 0.0F;
    while (a.state().bow().get_arrows_loosed() < 2 && waited < 3.0F) {
        a.pull(true);
        a.tick();
        a.pull(false);
        a.tick();
        waited += 2.0F * tick_seconds;
    }
    REQUIRE(a.state().bow().get_arrows_loosed() == 2);
    REQUIRE(a.shots().get_launched_count() == 2);
}

TEST_CASE("a dodge drops the draw and no arrow leaves", "[game][bow]") {
    archer a;

    a.pull(true);
    a.run_for(0.4F);
    REQUIRE(a.state().bow().get_bow_phase() == game::bow_phase::drawing);

    a.mapper().key(keys::LEFT_CONTROL, true);
    a.tick();
    a.mapper().key(keys::LEFT_CONTROL, false);
    a.tick();

    REQUIRE(a.state().dodge().is_dodging());
    REQUIRE(a.state().bow().get_bow_phase() == game::bow_phase::rest);
    REQUIRE_FALSE(a.state().bow().has_nocked_arrow());

    a.pull(false);
    a.run_for(1.5F);
    REQUIRE(a.state().bow().get_arrows_loosed() == 0);
    REQUIRE(a.shots().get_launched_count() == 0);
}

TEST_CASE("drawing or aiming puts the archer in the stance, facing the look", "[game][bow]") {
    archer a;
    REQUIRE_FALSE(a.state().locomotion().is_in_stance());

    a.mapper().cursor_at(0.0, 0.0);
    a.tick();
    a.mapper().cursor_at(900.0, 0.0);
    a.tick();

    a.mapper().button(mouse::buttons::RIGHT, true);
    a.run_for(0.6F);
    REQUIRE(a.state().bow().is_aiming());
    REQUIRE(a.state().locomotion().is_in_stance());
    REQUIRE(a.state().locomotion().is_braced());
    REQUIRE_FALSE(a.state().shield().is_guarding());

    const vec3f look =
        a.world.get<game::control_component>(a.player).get_frame().look_forward_flat();
    const auto rotation = a.world.get<ecs::transform_component>(a.player).get_rotation();
    REQUIRE(std::abs(math::dot(rotation, math::quat_look_y(look))) > 0.999F);

    a.mapper().button(mouse::buttons::RIGHT, false);
    a.run_for(0.2F);
    REQUIRE_FALSE(a.state().bow().is_aiming());
    REQUIRE_FALSE(a.state().locomotion().is_in_stance());

    a.pull(true);
    a.run_for(0.2F);
    REQUIRE(a.state().locomotion().is_in_stance());
    REQUIRE_FALSE(a.state().bow().is_aiming());
}

TEST_CASE("the arrow is sighted from where the app says the eye is", "[game][bow]") {
    archer a;
    auto& input = a.world.system<game::control_system>();
    const auto& frame = a.world.get<game::control_component>(a.player).get_frame();
    REQUIRE_FALSE(frame.aim_origin.has_value());

    const vec3f feet = a.world.get<ecs::transform_component>(a.player).get_position();
    const vec3f eye  = feet + vec3f{0.0F, 150.0F, 0.0F};
    input.mapper().aim_from(eye);
    a.tick();
    REQUIRE(frame.aim_origin == eye);

    a.pull(true);
    a.run_for(1.2F);
    a.pull(false);
    REQUIRE(a.wait_for_arrow(1.0F) < 1.0F);
    a.tick();

    const auto loosed = a.flying_velocity();
    REQUIRE(loosed.has_value());
    REQUIRE(math::normalize(*loosed).y > -0.08F);
}

TEST_CASE("walking off a ledge keeps the draw and the aim", "[game][bow]") {
    archer a;

    a.mapper().button(mouse::buttons::RIGHT, true);
    a.pull(true);
    a.run_for(0.3F);
    REQUIRE(a.state().bow().get_bow_phase() == game::bow_phase::drawing);
    REQUIRE(a.state().bow().is_aiming());

    const vec3f stood = a.world.get<ecs::transform_component>(a.player).get_position();
    a.world.system<ecs::transform_system>().modify(a.player).set_position(
        stood + vec3f{0.0F, static_cast<float32>(units_per_voxel) * 1.5F, 0.0F}
    );
    a.run_for(0.2F);

    REQUIRE(a.state().locomotion().get_air_state() == game::air_state::falling);
    REQUIRE(a.state().bow().get_bow_phase() != game::bow_phase::rest);
    REQUIRE(a.state().bow().has_nocked_arrow());
    REQUIRE(a.state().bow().is_aiming());
    REQUIRE(a.state().locomotion().is_in_stance());

    a.run_for(1.0F);
    REQUIRE(a.state().locomotion().get_air_state() == game::air_state::ground);
    REQUIRE(a.state().bow().get_bow_phase() == game::bow_phase::holding);

    a.pull(false);
    REQUIRE(a.wait_for_arrow(1.0F) < 1.0F);
}

TEST_CASE("the archer still hops onto a step while aiming or drawing", "[game][bow]") {
    archer a;
    const auto hop = [&] {
        return a.world.get<ecs::walker_gait_component>(a.player).gait.step_hop_voxels;
    };
    const float32 free_hop = hop();
    REQUIRE(free_hop > 0.0F);

    a.mapper().button(mouse::buttons::RIGHT, true);
    a.run_for(0.2F);
    REQUIRE(a.state().bow().is_aiming());
    REQUIRE(hop() == free_hop);

    a.mapper().button(mouse::buttons::RIGHT, false);
    a.pull(true);
    a.run_for(0.2F);
    REQUIRE(a.state().bow().get_bow_phase() == game::bow_phase::drawing);
    REQUIRE(hop() == free_hop);
}

TEST_CASE("a jump drops the draw, and a pull still held draws again on landing", "[game][bow]") {
    archer a;

    a.mapper().button(mouse::buttons::RIGHT, true);
    a.pull(true);
    a.run_for(0.4F);
    REQUIRE(a.state().bow().get_bow_phase() == game::bow_phase::drawing);

    a.mapper().key(keys::SPACE, true);
    a.tick();
    a.mapper().key(keys::SPACE, false);
    a.run_for(0.1F);

    REQUIRE(a.state().locomotion().get_air_state() != game::air_state::ground);
    REQUIRE(a.state().bow().get_bow_phase() == game::bow_phase::rest);
    REQUIRE_FALSE(a.state().bow().has_nocked_arrow());
    REQUIRE_FALSE(a.state().bow().is_aiming());

    float32 waited = 0.0F;
    while (a.state().locomotion().get_air_state() != game::air_state::ground && waited < 3.0F) {
        a.tick();
        waited += tick_seconds;
    }
    a.run_for(0.1F);

    REQUIRE(a.state().bow().is_aiming());
    REQUIRE(a.state().bow().get_bow_phase() == game::bow_phase::drawing);
    REQUIRE(a.state().bow().has_nocked_arrow());
    REQUIRE(a.shots().get_launched_count() == 0);
}

TEST_CASE("a pull held through a dodge draws again when the dodge ends", "[game][bow]") {
    archer a;

    a.pull(true);
    a.run_for(0.4F);

    a.mapper().key(keys::LEFT_CONTROL, true);
    a.tick();
    a.mapper().key(keys::LEFT_CONTROL, false);
    a.tick();
    REQUIRE(a.state().dodge().is_dodging());
    REQUIRE(a.state().bow().get_bow_phase() == game::bow_phase::rest);

    a.run_for(1.2F);
    REQUIRE_FALSE(a.state().dodge().is_dodging());
    REQUIRE(a.state().bow().get_bow_phase() != game::bow_phase::rest);
    REQUIRE(a.shots().get_launched_count() == 0);

    a.pull(false);
    REQUIRE(a.wait_for_arrow(1.0F) < 1.0F);
}

TEST_CASE("the second arrow in a row is drawn without lowering the bow", "[game][bow]") {
    archer a;

    a.pull(true);
    a.tick();
    a.pull(false);
    REQUIRE(a.wait_for_arrow(1.0F) < 1.0F);
    a.run_for(0.3F);

    a.pull(true);
    a.run_for(0.1F);
    REQUIRE(a.state().bow().get_bow_phase() == game::bow_phase::drawing);
    REQUIRE(a.action_state() == "bow_redraw");
}

// см. docs/ENGINE.md#расход-стрел
TEST_CASE("a shot takes one arrow from the bag and a dropped draw takes none", "[game][bow]") {
    archer a{true};
    REQUIRE(a.state().hands().has_bow());
    REQUIRE(a.arrows() == 20);

    a.pull(true);
    a.run_for(0.4F);
    a.mapper().key(keys::LEFT_CONTROL, true);
    a.tick();
    a.mapper().key(keys::LEFT_CONTROL, false);
    a.pull(false);
    a.run_for(1.5F);
    REQUIRE(a.shots().get_launched_count() == 0);
    CHECK(a.arrows() == 20);

    a.pull(true);
    a.run_for(1.2F);
    a.pull(false);
    REQUIRE(a.wait_for_arrow(1.0F) < 1.0F);
    a.tick();
    CHECK(a.shots().get_launched_count() == 1);
    CHECK(a.arrows() == 19);
}

TEST_CASE("with no arrows in the bag the bow is not drawn", "[game][bow]") {
    archer a{true};
    a.keep_arrows(0);

    a.pull(true);
    a.run_for(0.4F);
    CHECK(a.state().bow().get_bow_phase() == game::bow_phase::rest);
    CHECK_FALSE(a.state().bow().has_nocked_arrow());
    CHECK(a.state().bow().get_dry_count() == 1);
    CHECK(a.state().bow().get_dry_seconds_left() > 0.0F);
    a.pull(false);
    a.run_for(1.0F);
    CHECK(a.shots().get_launched_count() == 0);
    CHECK(a.state().bow().get_dry_seconds_left() == 0.0F);
}

TEST_CASE("a draw is let down when the last arrow leaves the bag", "[game][bow]") {
    archer a{true};
    a.keep_arrows(1);

    a.pull(true);
    a.run_for(0.3F);
    REQUIRE(a.state().bow().get_bow_phase() == game::bow_phase::drawing);
    a.keep_arrows(0);
    a.tick();
    CHECK(a.state().bow().get_bow_phase() == game::bow_phase::rest);
    a.pull(false);
    a.run_for(1.0F);
    CHECK(a.shots().get_launched_count() == 0);
}

TEST_CASE("the volley looses what the bag holds, from the middle of its fan outwards", "[game][bow]") {
    archer a{true};
    const game::fighter_tuning tuning{a.world};
    const uint32 volley = tuning.bow().volley_arrows;
    REQUIRE(volley >= 3);
    const float32 step = tuning.bow().volley_cone_degrees / static_cast<float32>(volley - 1);
    a.keep_arrows(0);
    a.run_for(0.3F);
    const float32 energy = a.state().resource().get_value();

    a.tap(keys::Q);
    a.run_for(0.5F);
    CHECK(a.state().bow().get_volley_count() == 0);
    CHECK(a.state().bow().get_dry_count() == 1);
    CHECK(a.state().resource().get_value() >= energy);

    a.keep_arrows(2);
    a.tap(keys::Q);
    for (float32 waited = 0.0F; a.shots().get_launched_count() < 2 && waited < 1.0F; waited += tick_seconds) {
        a.tick();
    }
    CHECK(a.state().bow().get_volley_count() == 1);
    REQUIRE(a.shots().get_launched_count() == 2);
    CHECK(a.arrows() == 0);

    std::vector<vec3f> headings;
    a.world.for_each<game::projectile_component>([&](ecs::entity, const game::projectile_component& shot) {
        const vec3f flat{shot.get_velocity().x, 0.0F, shot.get_velocity().z};
        headings.push_back(math::normalize(flat));
    });
    REQUIRE(headings.size() == 2);
    const float32 apart = math::degrees(std::acos(std::clamp(math::dot(headings[0], headings[1]), -1.0F, 1.0F)));
    CHECK(apart == Catch::Approx(step).margin(0.5F));
}
