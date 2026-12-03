#include <catch2/catch_test_macros.hpp>

import std;

import vw.core;
import vw.world.content;
import vw.world;
import vw.game;

using namespace vw;

namespace {

constexpr std::array<std::string_view, 6> part_names{
    "body",
    "head",
    "hand_right",
    "hand_left",
    "foot_right",
    "foot_left",
};

struct undead_world {
    ecs::world world;
    vw::content::vox_parser_plain parser;
    vw::content::model_library library{
        world.system<vw::ecs::model_system>().store(), world.catalog(), VW_ASSET_DIR
    };
    vw::content::asset_storage assets{parser, library};

    undead_world() {
        game::load_content(assets, game::item_catalog{});
        game::install_systems(world, assets);
    }
};

}  // namespace

TEST_CASE(
    "skeleton combat archetypes use the single production undead body", "[game][undead]"
) {
    CHECK(game::skeleton_recipe.body == "p_undead");
    CHECK(game::skeleton_recipe.arms == game::loadout::melee);
    CHECK(game::skeleton_recipe.health == 40);
    CHECK(game::skeleton_recipe.stats.weapon_damage == 26.0f);
    CHECK(game::skeleton_archer_recipe.body == "p_undead");
    CHECK(game::skeleton_archer_recipe.arms == game::loadout::bow);
    CHECK(game::skeleton_archer_recipe.health == 32);
    CHECK(game::skeleton_archer_recipe.stats.weapon_damage == 10.0f);
    for (const auto& recipe : {game::skeleton_recipe, game::skeleton_archer_recipe}) {
        CHECK_FALSE(recipe.dodges);
        CHECK(recipe.side == game::faction::undead);
        CHECK(recipe.moves == game::skeleton_moves);
        CHECK(recipe.stats.main_attribute == 0.0f);
        CHECK(recipe.stats.armor == 0.0f);
        CHECK(recipe.stats.crit_chance == 0.0f);
        CHECK(recipe.stats.tier == 1);
        CHECK(recipe.stats.steadiness == game::poise::none);
        CHECK_FALSE(recipe.stats.aims_at_zones);
        CHECK(recipe.innards == color_ids::gray[16]);
        CHECK(recipe.kind == "skeleton");
        CHECK(recipe.rank == game::loot_rank::common);
        CHECK(recipe.mass == 60.0f);
    }
}

TEST_CASE(
    "normal content loading spawns only approved animated revivable skeletons", "[game][undead]"
) {
    undead_world fixture;
    auto& world = fixture.world;
    for (const std::string_view draft : {
             "p_undead_draft_fresh",
             "p_undead_draft_withered",
             "p_undead_draft_swamp",
         }) {
        CHECK(fixture.assets.get_prefab(draft) == nullptr);
    }
    for (const auto& recipe : {game::skeleton_recipe, game::skeleton_archer_recipe}) {
        INFO((recipe.arms == game::loadout::bow ? "archer" : "melee"));
        REQUIRE(fixture.assets.get_prefab(recipe.body) != nullptr);
        const auto fighter = world.system<game::fighter_system>().spawn(recipe);
        const game::fighter_view view{world, fighter};
        REQUIRE(world.get<ecs::animation_fsm_component>(fighter).machine_count() == 2);
        CHECK(world.get<game::faction_component>(fighter).get_faction() == game::faction::undead);
        CHECK(view.vigor().health == recipe.health);
        CHECK(view.hands().has_weapon() == (recipe.arms == game::loadout::melee));
        CHECK(view.hands().has_bow() == (recipe.arms == game::loadout::bow));
        CHECK(view.hands().has_shield() == (recipe.arms == game::loadout::melee));
        CHECK_FALSE(world.has<game::dodge_component>(fighter));
        CHECK(world.get<game::loot_identity_component>(fighter).kind == recipe.kind);
        const auto& parts = view.rig().get_parts();
        REQUIRE(parts.size() == part_names.size());
        for (std::size_t index = 0; index < parts.size(); ++index) {
            INFO(part_names[index]);
            REQUIRE(parts[index].is_valid());
            const auto& slot = world.get<ecs::variant_slot_component>(parts[index]);
            REQUIRE(slot.candidates.size() == 1);
            CHECK(slot.selected == 0);
            CHECK(
                slot.selected_ref() ==
                vw::content::asset_ref{
                    std::format("models/p_undead/m_{}_skeleton.voxm", part_names[index])
                }
            );
            const auto& model = world.get<ecs::model_component>(parts[index]);
            REQUIRE(model.has_model());
            CHECK(model.source == slot.selected_ref());
            CHECK(world.get<game::hurtbox_component>(parts[index]).get_owner() == fighter);
        }
        REQUIRE(world.system<game::humanoid_system>().select_variant(fighter, 0));
        if (recipe.arms == game::loadout::melee) {
            game::command_frame attack;
            attack.pressed = game::action_bit(game::command_action::attack);
            attack.held    = attack.pressed;
            world.system<game::control_system>().submit(fighter, attack);
            world.step();
            CHECK(view.sword().swing_count == 1);
        }
        REQUIRE(world.system<game::humanoid_reaction_system>().die(fighter));
        world.system<game::fighter_system>().revive(fighter);
        CHECK_FALSE(view.status().dead);
        CHECK(view.vigor().health == recipe.health);
        for (const ecs::entity part : parts) {
            CHECK(world.get<ecs::variant_slot_component>(part).selected == 0);
            CHECK(
                world.get<ecs::model_component>(part).source ==
                world.get<ecs::variant_slot_component>(part).selected_ref()
            );
        }
        const auto outside = world.system<game::humanoid_system>().select_variant(fighter, 1);
        REQUIRE_FALSE(outside);
        CHECK(outside.error() == ecs::variant_error::out_of_range);
        for (const ecs::entity part : parts) {
            CHECK(world.get<ecs::variant_slot_component>(part).selected == 0);
            CHECK(
                world.get<ecs::model_component>(part).source ==
                world.get<ecs::variant_slot_component>(part).selected_ref()
            );
        }
        world.destroy(fighter);
    }
}

TEST_CASE(
    "humanoid variants switch a test-only multi-candidate body coherently",
    "[game][undead][variant]"
) {
    undead_world fixture;
    auto& world        = fixture.world;
    const auto fighter = world.system<game::fighter_system>().spawn(game::skeleton_recipe);
    const auto parts   = game::fighter_view{world, fighter}.rig().get_parts();
    REQUIRE(parts.size() == part_names.size());
    std::array<vw::content::asset_ref, 6> originals;
    for (std::size_t index = 0; index < parts.size(); ++index) {
        auto& slot = world.edit<ecs::variant_slot_component>(parts[index]);
        REQUIRE(slot.candidates.size() == 1);
        originals[index]  = slot.selected_ref();
        const auto& human = fixture.assets.get_entity("p_humanoid", part_names[index]);
        slot.candidates.emplace_back(std::string{human.value_of("model")});
        REQUIRE(slot.candidates.size() == 2);
    }

    SECTION("all six candidates change and can change back") {
        REQUIRE(world.system<game::humanoid_system>().select_variant(fighter, 1));
        for (std::size_t index = 0; index < parts.size(); ++index) {
            const auto& slot  = world.get<ecs::variant_slot_component>(parts[index]);
            const auto& model = world.get<ecs::model_component>(parts[index]);
            CHECK(slot.selected == 1);
            CHECK(model.source == slot.candidates[1]);
            CHECK(
                model.handle.id() == fixture.assets.get_model("p_humanoid", part_names[index]).id()
            );
            CHECK(model.source != originals[index]);
        }
        REQUIRE(world.system<game::humanoid_system>().select_variant(fighter, 0));
        for (std::size_t index = 0; index < parts.size(); ++index) {
            CHECK(world.get<ecs::variant_slot_component>(parts[index]).selected == 0);
            CHECK(world.get<ecs::model_component>(parts[index]).source == originals[index]);
        }
    }

    SECTION("a failure at the last part does not change earlier parts") {
        auto expected = ecs::variant_error::load_failed;
        SECTION("missing model") {
            world.edit<ecs::variant_slot_component>(parts.back()).candidates[1] =
                vw::content::asset_ref{"models/test_fixture_missing.voxm"};
        }
        SECTION("unsupported candidate kind") {
            expected = ecs::variant_error::unsupported_kind;
            world.edit<ecs::variant_slot_component>(parts.back()).candidates[1] =
                vw::content::asset_ref{"prefabs/p_humanoid.vox"};
        }
        SECTION("missing candidate") {
            expected = ecs::variant_error::out_of_range;
            world.edit<ecs::variant_slot_component>(parts.back()).candidates.pop_back();
        }
        SECTION("missing slot") {
            expected = ecs::variant_error::no_slot;
            world.modify(parts.back()).without<ecs::variant_slot_component>();
        }
        const auto failed = world.system<game::humanoid_system>().select_variant(fighter, 1);
        REQUIRE_FALSE(failed);
        CHECK(failed.error() == expected);
        for (std::size_t index = 0; index < parts.size(); ++index) {
            if (const auto* slot = world.try_get<ecs::variant_slot_component>(parts[index])) {
                CHECK(slot->selected == 0);
            }
            const auto& model = world.get<ecs::model_component>(parts[index]);
            CHECK(model.source == originals[index]);
            CHECK(
                model.handle.id() == fixture.assets.get_model("p_undead", part_names[index]).id()
            );
        }
    }
}

TEST_CASE(
    "humanoid variant selection refuses entities without a humanoid rig", "[game][undead][variant]"
) {
    undead_world fixture;
    const auto entity = fixture.world.create().get_entity();
    const auto failed = fixture.world.system<game::humanoid_system>().select_variant(entity, 0);
    REQUIRE_FALSE(failed);
    CHECK(failed.error() == ecs::variant_error::no_slot);
}
