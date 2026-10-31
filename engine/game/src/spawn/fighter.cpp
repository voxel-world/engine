module vw.game;

import std;
import vw.core;
import vw.ecs;
import vw.world;

namespace vw::game {

auto fighter_tuning::drive() const -> drive_tuning& {
    return world_->system<body_drive_system>().tuning();
}

auto fighter_tuning::air() const -> air_tuning& {
    return world_->system<body_air_system>().tuning();
}

auto fighter_tuning::pose() const -> pose_tuning& {
    return world_->system<body_pose_system>().tuning();
}

auto fighter_tuning::dodge() const -> dodge_tuning& {
    return world_->system<dodge_system>().tuning();
}

auto fighter_tuning::stamina() const -> stamina_tuning& {
    return world_->system<stamina_system>().tuning();
}

auto fighter_tuning::sword() const -> sword_tuning& {
    return world_->system<sword_moves_system>().tuning();
}

auto fighter_tuning::bow() const -> bow_tuning& {
    return world_->system<bow_moves_system>().tuning();
}

fighter_system::fighter_system(
    ecs::world& w, class_catalog classes
)
    : world_{&w}, classes_{std::move(classes)} {}

auto fighter_system::spawn(
    const fighter_recipe& recipe
) -> ecs::entity {
    const auto fighter = world_->system<humanoid_system>().spawn(recipe.body);
    world_->modify(fighter).with<equipment_component>().with<fighter_component>();
    const auto parts = world_->get<humanoid_rig_component>(fighter).get_parts();
    const std::array<body_zone, 6> zones{
        body_zone::torso, body_zone::head, body_zone::limb,
        body_zone::limb,  body_zone::limb, body_zone::limb,
    };
    for (std::size_t index = 0; index < parts.size(); ++index) {
        if (parts[index].is_valid()) {
            world_->modify(parts[index]).with(hurtbox_component{fighter, zones[index]});
        }
    }
    if (!world_->has<control_component>(fighter)) {
        world_->modify(fighter).with<control_component>();
    }
    world_->system<combat_system>().enlist(fighter, recipe.side, recipe.health, recipe.stats);
    {
        auto& made  = world_->registry().get<fighter_component>(fighter);
        made.moves = recipe.moves;
        made.mass  = recipe.mass;
    }
    world_->modify(fighter).with(gore_component{.innards = recipe.innards});
    if (!recipe.kind.empty()) {
        world_->modify(fighter).with(loot_identity_component{.kind = std::string{recipe.kind}, .rank = recipe.rank});
    }
    world_->edit<ecs::rigid_body_component>(fighter).mass = recipe.mass;
    if (recipe.dodges) {
        world_->system<dodge_system>().grant(fighter);
        world_->system<stamina_system>().grant(fighter);
    }
    arm(fighter, recipe.arms);
    return fighter;
}

// см. docs/architecture/game-combat.md#игра-и-бой
auto fighter_system::spawn_at(
    const fighter_recipe& recipe, const vec2f& post, float32 clearance_voxels
) -> ecs::entity {
    constexpr float32 above_ground = 500.0f;
    const auto fighter             = spawn(recipe);
    world_->edit<ecs::transform_component>(fighter).set_position({post.x, above_ground, post.y});
    world_->system<surface_placement_system>().place(fighter, post, clearance_voxels);
    return fighter;
}

auto fighter_system::revive(
    ecs::entity fighter
) -> void {
    world_->system<combat_system>().restore(fighter);
    static_cast<void>(world_->system<humanoid_reaction_system>().revive(fighter));
    world_->edit<ecs::rigid_body_component>(fighter).velocity = {0.0f, 0.0f, 0.0f};
}

auto fighter_system::add_move_set(
    move_set set
) -> void {
    move_sets_.push_back(std::move(set));
}

auto fighter_system::give_(
    ecs::entity fighter, item_kind item, const move_table& moves
) -> void {
    const auto set = std::ranges::find(move_sets_, item, &move_set::item);
    if (set == move_sets_.end()) {
        return;
    }
    if (item != item_kind::none && !world_->system<equipment_system>().hold(fighter, item)) {
        return;
    }
    set->grant(fighter, moves);
}

auto fighter_system::arm(
    ecs::entity fighter, loadout wanted
) -> void {
    held_kit kit;
    if (wanted == loadout::melee) {
        kit.weapon  = item_kind::sword;
        kit.offhand = item_kind::shield;
    } else if (wanted == loadout::bow) {
        kit.weapon = item_kind::bow;
    }
    hold(fighter, kit);
}

// см. docs/architecture/game-combat.md#игра-и-бой
auto fighter_system::hold(
    ecs::entity fighter, const held_kit& kit
) -> void {
    if (!world_->has<humanoid_rig_component>(fighter) || !world_->has<fighter_component>(fighter)) {
        return;
    }

    for (const move_set& set : move_sets_) {
        set.revoke(fighter);
    }
    world_->system<equipment_system>().put_away(fighter);

    auto& made       = world_->registry().get<fighter_component>(fighter);
    move_table moves = made.moves;
    if (kit.block_durability > 0.0f) {
        moves.shield.block = kit.block_threshold;
        moves.shield.guard = kit.block_durability;
    }
    give_(fighter, kit.weapon, moves);
    if (kit.offhand != item_kind::none) {
        give_(fighter, kit.offhand, moves);
    }

    const auto held = std::ranges::find(move_sets_, kit.weapon, &move_set::item);
    made.loadout   = held != move_sets_.end() ? held->arms : loadout::unarmed;
}

// см. docs/architecture/game-combat.md#игра-и-бой
auto fighter_system::become(
    ecs::entity fighter, class_kind wanted
) -> void {
    const class_def& spec = classes_.get(wanted);
    if (!world_->has<fighter_component>(fighter) || spec.kind == class_kind::none) {
        return;
    }

    class_component chosen;
    chosen.kind = wanted;
    world_->modify(fighter).with(std::move(chosen));

    if (auto* stats = world_->try_edit<combat_stats_component>(fighter)) {
        stats->armor      = spec.armor;
        stats->steadiness = spec.steadiness;
    }
    world_->system<combat_system>().resize(fighter, spec.health);
    world_->system<dodge_system>().grant(fighter, spec.dodge);
    world_->system<stamina_system>().grant(fighter);
    world_->system<resource_system>().grant(fighter, spec.resource);
    world_->system<effects_system>().grant(fighter);
    world_->system<effects_system>().stop(fighter);
    if (world_->has<outfit_component>(fighter)) {
        world_->system<outfit_system>().start_as(fighter, wanted);
    } else {
        arm(fighter, spec.arms);
    }
}

auto fighter_system::update(float32) -> void {}

}  // namespace vw::game
