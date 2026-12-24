#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>
#include <catch2/generators/catch_generators.hpp>

import std;

import vw.core;
import vw.gfx.window;
import vw.world.content;
import vw.world;
import vw.game.worldgen;
import vw.game;
import vw.game.client;
import vw.gfx;
import vw.testing;

using namespace vw;

namespace {

auto classes_of_game() -> const game::class_catalog& {
    static const game::class_catalog loaded = [] {
        auto read = game::class_catalog::load(std::string{VW_ASSET_DIR} + "/data/classes.json");
        REQUIRE(read.has_value());
        return std::move(*read);
    }();
    return loaded;
}

auto class_named(
    std::string_view id
) -> game::class_kind {
    const auto found = classes_of_game().find(id);
    REQUIRE(found.has_value());
    return *found;
}

struct yard {
    ecs::world world;
    vw::content::model_library library{
        world.system<vw::ecs::model_system>().store(), world.catalog(), VW_ASSET_DIR
    };
    vw::content::asset_storage assets{testing::shelf().parser(), library};

    yard() {
        auto items = game::item_catalog::load(std::string{VW_ASSET_DIR} + "/data/items.json");
        REQUIRE(items.has_value());
        for (const std::string_view name :
             {"p_humanoid",
              "p_skeleton",
              "p_sword",
              "p_shield",
              "p_bow",
              "p_arrow",
              "p_loot_bag",
              "p_chest",
              "p_altar"}) {
            testing::shelf().load(
                assets,
                std::string{name},
                vw::content::asset_ref{std::format("prefabs/{}.vox", name)}
            );
        }
        for (const game::item_template& kind : items->kinds()) {
            for (const std::string& piece : kind.looks.prefabs) {
                testing::shelf().load(
                    assets, piece, vw::content::asset_ref{std::format("prefabs/{}.vox", piece)}
                );
            }
        }
        auto loot = game::loot_catalog::load(
            std::string{VW_ASSET_DIR} + "/data/loot.json", *items, classes_of_game()
        );
        REQUIRE(loot.has_value());
        gfx::install_presentation(world);
        client::install_systems(
            world, assets, std::move(*items), {}, std::move(*loot), classes_of_game()
        );
    }

    [[nodiscard]] auto lying() -> std::vector<game::item> {
        std::vector<game::item> found;
        world.for_each<game::dropped_component>(
            [&](ecs::entity, const game::dropped_component& one) { found.push_back(one.thing); }
        );
        return found;
    }

    [[nodiscard]] auto ground() -> game::ground_item_system& {
        return world.system<game::ground_item_system>();
    }

    [[nodiscard]] auto chests() -> game::chest_system& {
        return world.system<game::chest_system>();
    }

    [[nodiscard]] auto thing(
        std::string_view id, uint32 count = 1
    ) -> game::item {
        const auto& items = world.resource<game::item_catalog>();
        game::item made   = items.plain(*items.find(id));
        made.count        = count;
        return made;
    }

    [[nodiscard]] auto taker(
        const vec3f& at = {0.0F, 0.0F, 0.0F}
    ) -> ecs::entity {
        const auto fighter = world.system<game::fighter_system>().spawn();
        world.system<game::outfit_system>().grant(fighter);
        world.system<client::local_control_system>().control_locally(fighter);
        world.edit<ecs::transform_component>(fighter).set_position(at);
        return fighter;
    }

    [[nodiscard]] auto bag_of(
        ecs::entity fighter
    ) -> std::span<const std::optional<game::item>> {
        return world.get<game::inventory_component>(fighter).get_bag();
    }

    [[nodiscard]] auto count_of(
        ecs::entity fighter, std::string_view id
    ) -> uint32 {
        const auto& items = world.resource<game::item_catalog>();
        uint32 count      = 0;
        for (const auto& one : bag_of(fighter)) {
            if (one && items.kind(one->kind).id == id) {
                count += one->count;
            }
        }
        return count;
    }

    [[nodiscard]] auto chest(
        std::string_view kind = {}
    ) -> std::pair<ecs::entity, ecs::entity> {
        const auto node = [&](std::string_view name) {
            const auto made =
                world.create()
                    .with<ecs::hierarchy_component>()
                    .with<ecs::transform_component>()
                    .with<ecs::spatial_component>()
                    .get_entity();
            ecs::apply_node(world, made, assets.get_entity("p_chest", name), assets.library());
            return made;
        };
        const auto root = node("root");
        const auto lid  = node("lid");
        world.system<ecs::hierarchy_system>().set_parent(lid, root);
        chests().make_chest(root, "p_chest", 1, kind);
        return {root, lid};
    }

    [[nodiscard]] auto held_in(
        ecs::entity chest
    ) -> std::vector<game::item> {
        std::vector<game::item> found;
        for (const auto& one : world.get<game::chest_component>(chest).contents) {
            if (one) {
                found.push_back(*one);
            }
        }
        return found;
    }

    [[nodiscard]] auto model_of(
        ecs::entity dropped
    ) -> vw::content::model {
        const ecs::entity shown = world.get<game::dropped_component>(dropped).shown;
        return world.get<ecs::model_component>(shown).handle;
    }
};

constexpr float32 tick_seconds = 1.0F / 60.0F;

constexpr testing::flat_ground yard_ground{.units_per_voxel = 8};

auto lay_level_plains(
    yard& place
) -> void {
    testing::lay_terrain(
        place.world,
        std::make_unique<game::perlin_terrain_generator>(testing::level_plains()),
        {.units_per_voxel = 8}
    );
}

struct field : yard {
    field() {
        testing::lay_ground(world, yard_ground);
    }

    auto tick() -> void {
        world.step();
    }

    auto run_for(
        float32 seconds
    ) -> void {
        for (float32 elapsed = 0.0F; elapsed < seconds; elapsed += tick_seconds) {
            tick();
        }
    }

    [[nodiscard]] auto place_of(
        ecs::entity dropped
    ) -> vec3f {
        return world.get<ecs::transform_component>(dropped).get_position();
    }

    [[nodiscard]] auto contact_of(
        ecs::entity dropped
    ) -> const ecs::rigid_body_state_component& {
        return world.get<ecs::rigid_body_state_component>(dropped);
    }

    [[nodiscard]] auto body_of(
        ecs::entity dropped
    ) -> const ecs::rigid_body_component& {
        return world.get<ecs::rigid_body_component>(dropped);
    }

    [[nodiscard]] auto settled_chest(
        const vec3f& above
    ) -> ecs::entity {
        const auto [root, lid] = chest();
        world.edit<ecs::transform_component>(root).set_position(above);
        world.system<game::surface_placement_system>().place_fixture(
            root, {above.x, above.z}, 1.0F
        );
        run_for(0.5F);
        REQUIRE(world.get<ecs::fixture_component>(root).is_seated());
        return root;
    }

    [[nodiscard]] auto floor_at(
        float32 x, float32 z
    ) -> float32 {
        const auto& grid       = *world.system<ecs::world_grid_system>().grid();
        const int32 voxel_size = grid.world_units_per_voxel();
        const auto top         = grid.get_surface_voxel_y(
            static_cast<int32>(std::floor(x / static_cast<float32>(voxel_size))),
            static_cast<int32>(std::floor(z / static_cast<float32>(voxel_size)))
        );
        REQUIRE(top.has_value());
        return static_cast<float32>((*top + 1) * voxel_size);
    }

    [[nodiscard]] auto fixture(
        float32 x, float32 z, const vec3f& size
    ) -> ecs::entity {
        const auto made =
            world.create()
                .with<ecs::hierarchy_component>()
                .with<ecs::transform_component>()
                .with<ecs::spatial_component>()
                .get_entity();
        world.modify(made).with(
            ecs::collider_component{{
                ecs::collider_box{
                    .name     = "body",
                    .position = {0.0F, size.y * 0.5F, 0.0F},
                    .size     = size,
                    .layers   = ecs::spatial_layer::solid
                },
            }}
        );
        world.edit<ecs::spatial_component>(made).layer = ecs::spatial_layer::fixture;
        world.edit<ecs::transform_component>(made).set_position({x, floor_at(x, z), z});
        world.modify(made).with<ecs::fixture_component>();
        tick();
        REQUIRE(world.get<ecs::fixture_component>(made).is_seated());
        return made;
    }

    [[nodiscard]] auto walker(
        const vec3f& at
    ) -> ecs::entity {
        const auto made =
            world.create()
                .with<ecs::hierarchy_component>()
                .with<ecs::transform_component>()
                .with<ecs::spatial_component>()
                .with<ecs::rigid_body_component>()
                .with<ecs::collider_component>()
                .with<ecs::walker_gait_component>()
                .get_entity();
        world.edit<ecs::spatial_component>(made).layer = ecs::spatial_layer::character;
        world.edit<ecs::collider_component>(made).set_body(
            {10.0F, 27.0F, 10.0F}, {0.0F, 13.5F, 0.0F}
        );
        world.edit<ecs::transform_component>(made).set_position(at);
        return made;
    }
};

auto looking_from(
    yard& place, ecs::entity fighter, const vec3f& eye
) -> client::input_frame {
    client::input_frame frame =
        client::from_command_frame(place.world.get<game::control_component>(fighter).frame);
    frame.aim_origin = eye;
    return frame;
}

struct fought {
    std::vector<int32> damage;
    std::vector<bool> crits;
    std::vector<game::item> lying;
    std::vector<vec3f> resting;
};

auto fight_with(
    uint64 seed
) -> fought {
    yard place;
    place.world.system<game::dice_system>().set_seed(seed);
    const auto hero           = place.taker();
    game::fighter_recipe sure = game::skeleton_recipe;
    sure.kind                 = "debug";
    const auto bones          = place.world.system<game::fighter_system>().spawn(sure);
    place.world.edit<ecs::transform_component>(bones).set_position({40.0F, 0.0F, 0.0F});
    place.world.step();

    fought made;
    auto& combat = place.world.system<game::combat_system>();
    for (const float32 multiplier : {0.4F, 0.4F, 1000.0F}) {
        const auto outcome = combat.land({
            .attacker          = hero,
            .target            = bones,
            .action_multiplier = multiplier,
            .point             = {40.0F, 14.0F, 0.0F},
            .unarmed           = true,
        });
        made.damage.push_back(outcome.damage);
        made.crits.push_back(outcome.crit);
        place.world.step();
    }
    for (uint32 tick = 0; tick < 90; ++tick) {
        place.world.step();
    }
    place.world.for_each<game::dropped_component, ecs::transform_component>(
        [&](
            ecs::entity, const game::dropped_component& one, const ecs::transform_component& placed
        ) {
            made.lying.push_back(one.thing);
            made.resting.push_back(placed.get_position());
        }
    );
    return made;
}

struct traced_blow {
    uint32 attacker          = 0;
    uint32 target            = 0;
    int32 damage             = 0;
    bool crit                = false;
    game::blow_result result = game::blow_result::ignored;
    game::body_zone zone     = game::body_zone::none;
    vec3f point{};

    [[nodiscard]] auto operator==(const traced_blow&) const -> bool = default;
};

struct heard_in_frames {
    std::vector<uint32> struck;
    std::vector<uint32> slain;
    std::vector<uint32> takers;
    std::vector<game::item> dropped;

    [[nodiscard]] auto operator==(const heard_in_frames&) const -> bool = default;
};

struct battle_end {
    heard_in_frames heard;
    uint32 numbers = 0;
    std::vector<traced_blow> blows;
    std::vector<vec3f> places;
    std::vector<int32> healths;
    std::vector<game::item> lying;
    std::vector<vec3f> resting;
    std::vector<std::optional<game::item>> bag;
};

class battle_trace_system final {
public:
    static constexpr std::string_view system_name = "battle_trace";

    explicit battle_trace_system(
        ecs::world& w
    )
        : world_{&w} {}

    auto watch(
        std::span<const ecs::entity> fighters, uint64 last_tick
    ) -> void {
        fighters_.assign(fighters.begin(), fighters.end());
        last_tick_ = last_tick;
    }

    auto update(
        float32
    ) -> void {
        if (world_->tick_count() > last_tick_) {
            return;
        }
        for (const game::blow_outcome& blow : world_->tick_events<game::blow_outcome>(blows_)) {
            end_.blows.push_back({
                .attacker = blow.attacker.index,
                .target   = blow.target.index,
                .damage   = blow.damage,
                .crit     = blow.crit,
                .result   = blow.result,
                .zone     = blow.zone,
                .point    = blow.point,
            });
        }
        for (const ecs::entity fighter : fighters_) {
            end_.places.push_back(world_->get<ecs::transform_component>(fighter).get_position());
            end_.healths.push_back(game::fighter_view{*world_, fighter}.vigor().health);
        }
        if (world_->tick_count() < last_tick_) {
            return;
        }
        world_->for_each<game::dropped_component, ecs::transform_component>(
            [&](ecs::entity,
                const game::dropped_component& one,
                const ecs::transform_component& placed) {
                end_.lying.push_back(one.thing);
                end_.resting.push_back(placed.get_position());
            }
        );
        const auto bag = world_->get<game::inventory_component>(fighters_.front()).get_bag();
        end_.bag.assign(bag.begin(), bag.end());
    }

    [[nodiscard]] auto end() const -> const battle_end& {
        return end_;
    }

private:
    ecs::world* world_;
    std::vector<ecs::entity> fighters_;
    uint64 last_tick_ = 0;
    battle_end end_;
    ecs::tick_event_cursor blows_;
};

constexpr uint64 battle_ticks = 240;

auto hero_frame_at(
    uint64 tick
) -> client::input_frame {
    client::input_frame frame;
    frame.tick               = tick;
    frame.look_yaw_degrees   = static_cast<float32>((tick * 3) % 360);
    frame.look_pitch_degrees = -50.0F;
    const auto attack        = client::action_bit(game::command_action::attack);
    const auto interact      = client::action_bit(game::command_action::interact);
    if (tick >= 20 && tick % 20 == 0) {
        frame.held    = attack;
        frame.pressed = attack;
    } else if (tick >= 20 && tick % 20 == 1) {
        frame.released = attack;
    }
    if (tick >= 30 && tick % 4 == 2) {
        frame.held |= interact;
        frame.pressed |= interact;
    }
    return frame;
}

auto battle_at(
    float32 frame_seconds
) -> battle_end {
    yard place;
    auto& w = place.world;
    testing::lay_ground(place.world, yard_ground);

    w.system<game::dice_system>().set_seed(15);
    auto& fighters  = w.system<game::fighter_system>();
    auto& placement = w.system<game::surface_placement_system>();
    const auto hero = fighters.spawn();
    w.system<game::outfit_system>().grant(hero);
    w.system<game::outfit_system>().start_as(hero, class_named("warrior"));
    w.system<game::combat_system>().resize(hero, 10000);
    placement.place(hero, {40.0F, 24.0F}, 1.0F);
    static_cast<void>(
        place.ground().drop({40.0F, 180.0F, 34.0F}, place.thing("helmet_heavy_templar_1"))
    );

    game::fighter_recipe rich = game::skeleton_recipe;
    rich.kind                 = "debug";
    const std::array foes{fighters.spawn(rich), fighters.spawn(game::skeleton_recipe)};
    placement.place(foes[0], {25.0F, 50.0F}, 1.0F);
    placement.place(foes[1], {55.0F, 50.0F}, 1.0F);
    for (const ecs::entity foe : foes) {
        w.system<game::brain_system>().grant(foe);
        w.system<game::combat_system>().resize(foe, 1);
    }

    auto& trace = w.add_system<battle_trace_system>(ecs::tick_stage::react);
    const std::array watched{hero, foes[0], foes[1]};
    trace.watch(watched, battle_ticks);

    auto& control = w.system<client::local_control_system>();
    for (uint64 tick = 1; tick <= battle_ticks; ++tick) {
        control.submit(hero, hero_frame_at(tick));
    }
    client::hud_memory memory;
    heard_in_frames heard;
    ecs::tick_event_cursor blows;
    ecs::tick_event_cursor deaths;
    ecs::tick_event_cursor pickups;
    ecs::tick_event_cursor drops;
    constexpr uint64 offer_tick = 150;
    bool offered                = false;
    while (w.tick_count() < battle_ticks) {
        w.update(frame_seconds);
        if (!offered && w.tick_count() >= offer_tick) {
            offered            = true;
            const float32 look = math::radians(240.0F);
            const vec3f stands = w.get<ecs::transform_component>(hero).get_position();
            const vec3f ahead  = {std::sin(look) * 10.0F, 12.0F, std::cos(look) * 10.0F};
            static_cast<void>(place.ground().drop(stands + ahead, place.thing("potion_1")));
        }
        client::remember_blows(w, hero, memory, frame_seconds);
        for (const game::blow_outcome& one : w.tick_events<game::blow_outcome>(blows)) {
            heard.struck.push_back(one.target.index);
        }
        for (const game::tick_death& one : w.tick_events<game::tick_death>(deaths)) {
            heard.slain.push_back(one.fighter.index);
        }
        for (const game::tick_pickup& one : w.tick_events<game::tick_pickup>(pickups)) {
            heard.takers.push_back(one.taker.index);
        }
        for (const game::tick_drop& one : w.tick_events<game::tick_drop>(drops)) {
            heard.dropped.push_back(one.thing);
        }
    }
    battle_end ended = trace.end();
    ended.heard      = std::move(heard);
    ended.numbers    = memory.shown_count;
    return ended;
}

}  // namespace

TEST_CASE(
    "a fight with one seed ends the same way and another seed ends otherwise", "[game][drops][dice]"
) {
    const auto first = fight_with(1);
    const auto again = fight_with(1);
    const auto other = fight_with(2);

    REQUIRE(first.lying.size() >= 6);
    CHECK(first.damage == again.damage);
    CHECK(first.crits == again.crits);
    CHECK(first.lying == again.lying);
    CHECK(first.resting == again.resting);
    CHECK((first.lying != other.lying || first.resting != other.resting));
}

TEST_CASE(
    "a fight with loot ends the same at any frame length", "[game][drops][tick]"
) {
    const auto slow = battle_at(1.0F / 30.0F);
    const auto fast = battle_at(1.0F / 144.0F);

    const auto last = std::span{slow.healths}.last(3);
    REQUIRE(slow.blows.size() >= 3);
    REQUIRE(last[1] == 0);
    REQUIRE(last[2] == 0);
    REQUIRE_FALSE(slow.lying.empty());
    REQUIRE(std::ranges::any_of(slow.bag, [](const auto& held) { return held.has_value(); }));
    CHECK(slow.blows == fast.blows);
    CHECK(slow.places == fast.places);
    CHECK(slow.healths == fast.healths);
    CHECK(slow.lying == fast.lying);
    CHECK(slow.resting == fast.resting);
    CHECK(slow.bag == fast.bag);
}

TEST_CASE(
    "a fight read once a frame gives the same tick events and damage numbers at any frame length",
    "[game][drops][tick]"
) {
    const auto slow = battle_at(1.0F / 30.0F);
    const auto fast = battle_at(1.0F / 144.0F);

    REQUIRE(slow.heard.struck.size() == slow.blows.size());
    REQUIRE(slow.heard.slain.size() == 2);
    REQUIRE_FALSE(slow.heard.takers.empty());
    REQUIRE(slow.heard.dropped.size() > 1);
    REQUIRE(slow.numbers > 0);
    CHECK(slow.heard == fast.heard);
    CHECK(slow.numbers == fast.numbers);
}

namespace {

class turn_watch_system final {
public:
    static constexpr std::string_view system_name = "turn_watch";

    explicit turn_watch_system(
        ecs::world& w
    )
        : world_{&w} {}

    auto update(
        float32
    ) -> void {
        counts_.clear();
        world_->for_each<game::brain_component>(
            [&](ecs::entity, const game::brain_component& mind) {
                if (!mind.holds_token()) {
                    return;
                }
                const auto found =
                    std::ranges::find(counts_, mind.get_target(), &turn_count::target);
                const uint32 now = found != counts_.end() ? ++found->taken : 1;
                if (found == counts_.end()) {
                    counts_.push_back({.target = mind.get_target(), .taken = 1});
                }
                most_ = std::max(most_, now);
            }
        );
    }

    [[nodiscard]] auto taken_on(
        ecs::entity target
    ) const -> uint32 {
        const auto found = std::ranges::find(counts_, target, &turn_count::target);
        return found != counts_.end() ? found->taken : 0;
    }

    [[nodiscard]] auto most_on_one() const -> uint32 {
        return most_;
    }

private:
    struct turn_count {
        ecs::entity target;
        uint32 taken = 0;
    };

    ecs::world* world_;
    std::vector<turn_count> counts_;
    uint32 most_ = 0;
};

auto stand_facing(
    ecs::world& w, ecs::entity fighter, const vec2f& spot, const vec3f& facing
) -> void {
    w.system<game::surface_placement_system>().place(fighter, spot, 1.0F);
    w.edit<ecs::transform_component>(fighter).set_rotation(math::quat_look_y(facing));
    w.system<game::body_drive_system>().face(fighter, facing);
}

auto alive(
    const ecs::world& w, std::span<const ecs::entity> fighters
) -> uint32 {
    return static_cast<uint32>(std::ranges::count_if(fighters, [&](ecs::entity fighter) {
        return !w.get<game::body_status_component>(fighter).dead;
    }));
}

}  // namespace

TEST_CASE(
    "skeletons waiting for a turn go for another fighter that has one free", "[game][crowd][brain]"
) {
    yard place;
    auto& w = place.world;
    testing::lay_ground(place.world, yard_ground);

    auto& fighters = w.system<game::fighter_system>();
    const std::array targets{fighters.spawn(), fighters.spawn()};
    for (const ecs::entity target : targets) {
        w.system<game::combat_system>().resize(target, 10000);
    }
    stand_facing(w, targets[0], {-40.0F, 0.0F}, {0.0F, 0.0F, 1.0F});
    stand_facing(w, targets[1], {40.0F, 0.0F}, {0.0F, 0.0F, 1.0F});

    std::array<ecs::entity, 4> skeletons{};
    for (std::size_t at = 0; at < skeletons.size(); ++at) {
        skeletons[at]   = fighters.spawn(game::skeleton_recipe);
        const float32 x = -70.0F + (20.0F * static_cast<float32>(at));
        stand_facing(w, skeletons[at], {x, 110.0F}, {0.0F, 0.0F, -1.0F});
        w.system<game::brain_system>().grant(skeletons[at]);
    }
    auto& turns = w.add_system<turn_watch_system>(ecs::tick_stage::react);

    for (int32 tick = 0; tick < 30; ++tick) {
        w.step();
    }
    for (const ecs::entity skeleton : skeletons) {
        REQUIRE(w.get<game::brain_component>(skeleton).get_target() == targets[0]);
    }

    for (int32 tick = 0; tick < 240; ++tick) {
        w.step();
    }
    CHECK(turns.taken_on(targets[0]) == 2);
    CHECK(turns.taken_on(targets[1]) == 2);
    CHECK(turns.most_on_one() == 2);
}

TEST_CASE(
    "a warrior brain strikes heavy by a charge, as the player does", "[game][crowd][brain]"
) {
    yard place;
    auto& w = place.world;
    testing::lay_ground(place.world, yard_ground);

    auto& fighters     = w.system<game::fighter_system>();
    const auto warrior = fighters.spawn();
    fighters.become(warrior, class_named("warrior"));
    stand_facing(w, warrior, {0.0F, 0.0F}, {0.0F, 0.0F, 1.0F});
    w.system<game::brain_system>().grant(
        warrior,
        {.behavior = game::brain_behavior::melee,
         .melee    = {.heavy_every = 2, .charges_heavy = true}}
    );

    game::fighter_recipe sturdy = game::skeleton_recipe;
    sturdy.arms                 = game::loadout::unarmed;
    const auto skeleton         = fighters.spawn(sturdy);
    w.system<game::combat_system>().resize(skeleton, 10000);
    stand_facing(w, skeleton, {0.0F, 60.0F}, {0.0F, 0.0F, -1.0F});

    const game::fighter_view its{w, warrior};
    for (int32 tick = 0; tick < 60 * 12 && its.sword().heavy_strike_count < 2; ++tick) {
        w.step();
    }
    CHECK(its.sword().charge_count >= 2);
    CHECK(its.sword().heavy_strike_count >= 2);
    CHECK(its.sword().refused_count == 0);
    CHECK(its.sword().whirl_count == 0);
}

namespace {

auto follower_of(
    ecs::world& w, ecs::entity leader, const vec2f& from
) -> ecs::entity {
    const auto made = w.system<game::fighter_system>().spawn();
    stand_facing(w, made, from, {0.0F, 0.0F, 1.0F});
    auto& brains = w.system<game::brain_system>();
    brains.grant(made, {.behavior = game::brain_behavior::melee});
    brains.follow(made, leader);
    return made;
}

auto flat_gap(
    const ecs::world& w, ecs::entity one, const vec3f& to
) -> float32 {
    const vec3f at = w.get<ecs::transform_component>(one).get_position();
    return std::hypot(at.x - to.x, at.z - to.z);
}

auto place_of(
    const ecs::world& w, ecs::entity one
) -> vec3f {
    return w.get<ecs::transform_component>(one).get_position();
}

auto drive(
    ecs::world& w, ecs::entity fighter, float32 yaw_degrees, float32 forward
) -> void {
    client::input_frame frame;
    frame.tick             = w.tick_count() + 1;
    frame.look_yaw_degrees = yaw_degrees;
    frame.move_forward     = forward;
    w.system<client::local_control_system>().submit(fighter, frame);
    w.step();
}

constexpr float32 corridor_from = 64.0F;
constexpr float32 corridor_to   = 240.0F;

auto dig_corridor(
    ecs::world& w
) -> void {
    auto& grid        = *w.system<ecs::world_grid_system>().grid();
    const int32 units = grid.world_units_per_voxel();
    const int32 floor = *grid.get_surface_voxel_y(0, 0) + 1;
    const int32 from  = static_cast<int32>(corridor_from) / units;
    const int32 to    = static_cast<int32>(corridor_to) / units;
    static_cast<void>(grid.fill_voxels({-2, floor, from}, {-2, floor + 5, to}, color_ids::gray[8]));
    static_cast<void>(grid.fill_voxels({2, floor, from}, {2, floor + 5, to}, color_ids::gray[8]));
    static_cast<void>(
        grid.fill_voxels({1, floor, from + 10}, {1, floor + 5, from + 12}, color_ids::gray[8])
    );
    w.step();
}

struct column {
    ecs::world* world = nullptr;
    ecs::entity leader;
    std::array<ecs::entity, 2> followers{};
};

auto lead_through(
    yard& place, bool followed
) -> column {
    auto& w = place.world;
    lay_level_plains(place);
    dig_corridor(w);
    column made{.world = &w};
    made.leader = w.system<game::fighter_system>().spawn();
    stand_facing(w, made.leader, {0.0F, 0.0F}, {0.0F, 0.0F, 1.0F});
    if (followed) {
        made.followers = {
            follower_of(w, made.leader, {-40.0F, -40.0F}),
            follower_of(w, made.leader, {40.0F, -40.0F}),
        };
    }
    for (int32 tick = 0; tick < 60; ++tick) {
        w.step();
    }
    return made;
}

}  // namespace

TEST_CASE(
    "followers come to random spots behind and beside a standing leader", "[game][crowd][brain]"
) {
    yard place;
    auto& w = place.world;
    testing::lay_ground(place.world, yard_ground);
    const auto leader = w.system<game::fighter_system>().spawn();
    stand_facing(w, leader, {0.0F, 0.0F}, {0.0F, 0.0F, 1.0F});
    const auto left   = follower_of(w, leader, {-150.0F, 200.0F});
    const auto right  = follower_of(w, leader, {150.0F, 200.0F});
    const auto& crowd = w.system<game::brain_system>().crowd();

    for (int32 tick = 0; tick < 60 * 6; ++tick) {
        w.step();
    }
    const vec3f at = place_of(w, leader);
    for (const ecs::entity follower : {left, right}) {
        const vec3f stood = place_of(w, follower);
        const vec3f away{stood.x - at.x, 0.0F, stood.z - at.z};
        const float32 gap = std::hypot(away.x, away.z);
        INFO("at " << stood.x << ", " << stood.z);
        CHECK(gap > crowd.following.follow_near - 25.0F);
        CHECK(gap < crowd.following.follow_far + 25.0F);
        CHECK(
            away.z / gap <
            std::cos(math::radians(180.0F - crowd.following.follow_arc_degrees)) + 0.3F
        );
        CHECK(w.get<game::brain_component>(follower).get_state() == game::brain_state::following);
    }
    CHECK(flat_gap(w, left, place_of(w, right)) > 20.0F);
}

TEST_CASE(
    "a follower near its leader stays put, and comes after it once it walks off",
    "[game][crowd][brain]"
) {
    yard place;
    auto& w = place.world;
    lay_level_plains(place);
    const auto leader = w.system<game::fighter_system>().spawn();
    stand_facing(w, leader, {0.0F, 0.0F}, {0.0F, 0.0F, 1.0F});
    const auto follower = follower_of(w, leader, {70.0F, 30.0F});
    for (int32 tick = 0; tick < 30; ++tick) {
        w.step();
    }
    const vec3f stood = place_of(w, follower);
    for (int32 tick = 0; tick < 60 * 3; ++tick) {
        w.step();
    }
    CHECK(flat_gap(w, follower, stood) < 5.0F);

    for (int32 tick = 0; tick < 60 * 3; ++tick) {
        drive(w, leader, 0.0F, 1.0F);
    }
    for (int32 tick = 0; tick < 60 * 4; ++tick) {
        drive(w, leader, 0.0F, 0.0F);
    }
    const auto& crowd = w.system<game::brain_system>().crowd();
    CHECK(place_of(w, leader).z > 200.0F);
    CHECK(flat_gap(w, follower, place_of(w, leader)) < crowd.following.follow_far + 25.0F);
    CHECK(place_of(w, follower).z < place_of(w, leader).z);
}

TEST_CASE(
    "a follower by a standing leader looks about and shifts on its own", "[game][crowd][brain]"
) {
    yard place;
    auto& w = place.world;
    testing::lay_ground(place.world, yard_ground);
    const auto leader = w.system<game::fighter_system>().spawn();
    stand_facing(w, leader, {0.0F, 0.0F}, {0.0F, 0.0F, 1.0F});
    const auto follower = follower_of(w, leader, {-150.0F, -200.0F});
    const auto& crowd   = w.system<game::brain_system>().crowd();
    for (int32 tick = 0; tick < 60 * 5; ++tick) {
        w.step();
    }

    const auto yaw_of = [&](ecs::entity one) {
        return w.get<game::control_component>(one).frame.look_yaw_degrees;
    };
    const vec3f began = place_of(w, follower);
    float32 last_yaw  = yaw_of(follower);
    float32 moved     = 0.0F;
    int32 copied      = 0;
    int32 turns       = 0;
    int32 ticks       = 0;
    for (; ticks < 60 * 20; ++ticks) {
        const float32 leader_yaw = static_cast<float32>(ticks) * 0.6F;
        const vec3f facing{
            std::sin(math::radians(leader_yaw)), 0.0F, std::cos(math::radians(leader_yaw))
        };
        w.edit<ecs::transform_component>(leader).set_rotation(math::quat_look_y(facing));
        w.system<game::body_drive_system>().face(leader, facing);
        w.step();
        const float32 yaw = yaw_of(follower);
        copied += std::abs(std::remainder(yaw - leader_yaw, 360.0F)) < 5.0F ? 1 : 0;
        if (std::abs(std::remainder(yaw - last_yaw, 360.0F)) > 0.5F) {
            ++turns;
        }
        last_yaw = yaw;
        moved    = std::max(moved, flat_gap(w, follower, began));
        CHECK(flat_gap(w, follower, place_of(w, leader)) < crowd.following.follow_settle_range);
    }
    INFO("copied " << copied << " turning ticks " << turns << " moved " << moved);
    CHECK(copied < ticks / 4);
    CHECK(turns > 20);
    CHECK(moved > 5.0F);
}

TEST_CASE(
    "followers come after the leader through a narrow corridor", "[game][crowd][brain]"
) {
    yard place;
    const column line = lead_through(place, true);
    auto& w           = place.world;

    int32 ticks = 0;
    for (; ticks < 60 * 20 && place_of(w, line.leader).z < corridor_to + 160.0F; ++ticks) {
        drive(w, line.leader, 0.0F, 1.0F);
    }
    REQUIRE(place_of(w, line.leader).z >= corridor_to + 160.0F);
    for (int32 tick = 0; tick < 60 * 5; ++tick) {
        drive(w, line.leader, 0.0F, 0.0F);
    }
    for (const ecs::entity follower : line.followers) {
        CHECK(flat_gap(w, follower, place_of(w, line.leader)) < 120.0F);
        CHECK(place_of(w, follower).z > corridor_to);
    }
}

TEST_CASE(
    "followers in a corridor give way to a leader coming back", "[game][crowd][brain]"
) {
    const auto walk_back = [](bool followed) {
        yard place;
        const column line = lead_through(place, followed);
        auto& w           = place.world;
        for (int32 tick = 0; tick < 60 * 20 && place_of(w, line.leader).z < 200.0F; ++tick) {
            drive(w, line.leader, 0.0F, 1.0F);
        }
        for (int32 tick = 0; tick < 60 * 3; ++tick) {
            drive(w, line.leader, 0.0F, 0.0F);
        }
        int32 ticks = 0;
        for (; ticks < 60 * 20 && place_of(w, line.leader).z > 0.0F; ++ticks) {
            drive(w, line.leader, 180.0F, 1.0F);
        }
        return ticks;
    };
    const int32 alone = walk_back(false);
    const int32 led   = walk_back(true);
    REQUIRE(alone < 60 * 20);
    CHECK(led <= alone + 30);
}

namespace {

class skill_watch_system final {
public:
    static constexpr std::string_view system_name = "skill_watch";

    explicit skill_watch_system(
        ecs::world& w
    )
        : world_{&w} {}

    auto watch(
        ecs::entity fighter
    ) -> void {
        fighter_ = fighter;
    }

    auto update(
        float32
    ) -> void {
        const game::ability_states held = game::abilities_of(*world_, fighter_);
        for (std::size_t slot = 0; slot < held.size(); ++slot) {
            if (held[slot].seconds_left > 0.0F || held[slot].active_left > 0.0F) {
                used_.insert(held[slot].id);
            }
        }
    }

    [[nodiscard]] auto has_used(
        game::ability_id ability
    ) const -> bool {
        return used_.contains(ability);
    }

private:
    ecs::world* world_;
    ecs::entity fighter_;
    std::set<game::ability_id> used_;
};

auto skilled_fight(
    yard& place, game::class_kind kind, std::span<const vec2f> foes
) -> ecs::entity {
    auto& w        = place.world;
    auto& fighters = w.system<game::fighter_system>();
    auto& brains   = w.system<game::brain_system>();
    testing::lay_ground(place.world, yard_ground);

    const auto hero = fighters.spawn();
    fighters.become(hero, kind);
    w.system<game::combat_system>().resize(hero, 10000);
    stand_facing(w, hero, {0.0F, 0.0F}, {0.0F, 0.0F, 1.0F});
    const bool archer = kind == class_named("archer");
    brains.grant(
        hero,
        {
            .behavior = archer ? game::brain_behavior::ranged : game::brain_behavior::melee,
            .melee    = {.charges_heavy = !archer},
            .skills   = archer ? classes_of_game().get(class_named("archer")).brain.skills :
                                 classes_of_game().get(class_named("warrior")).brain.skills,
        }
    );
    w.add_system<skill_watch_system>(ecs::tick_stage::react).watch(hero);

    for (const vec2f& at : foes) {
        const auto skeleton = fighters.spawn(game::skeleton_recipe);
        w.system<game::combat_system>().resize(skeleton, 400);
        stand_facing(w, skeleton, at, {0.0F, 0.0F, -1.0F});
        brains.grant(skeleton);
    }
    return hero;
}

auto fight_until_used(
    ecs::world& w, ecs::entity hero, std::span<const game::ability_id> wanted, uint32 dodges
) -> void {
    const auto& seen = w.system<skill_watch_system>();
    static_cast<void>(testing::wait_until(
        [&] {
            return w.get<game::dodge_component>(hero).count >= dodges &&
                std::ranges::all_of(wanted, [&](game::ability_id one) {
                       return seen.has_used(one);
                   });
        },
        [&] { w.step(); },
        60 * 40
    ));
}

}  // namespace

namespace {
class aim_watch_system final {
public:
    static constexpr std::string_view system_name = "aim_watch";

    explicit aim_watch_system(
        ecs::world& w
    )
        : world_{&w} {}

    auto watch(
        ecs::entity fighter
    ) -> void {
        fighter_ = fighter;
    }

    auto update(
        float32
    ) -> void {
        const auto* mind  = world_->try_get<game::brain_component>(fighter_);
        const auto* sword = world_->try_get<game::sword_moves_component>(fighter_);
        if (mind == nullptr || sword == nullptr || !mind->get_target().is_valid()) {
            return;
        }
        const game::ability_states held = game::abilities_of(*world_, fighter_);
        float32 charge_left             = 0.0F;
        for (const auto& one : held) {
            if (one.held && one.id == game::ability_id::charge) {
                charge_left = one.seconds_left;
            }
        }
        const bool swung    = sword->swing_count != swings_;
        const bool charged  = charge_left > 0.0F && charge_left_before_ <= 0.0F;
        swings_             = sword->swing_count;
        charge_left_before_ = charge_left;
        if (!swung && !charged) {
            return;
        }
        const vec3f at = world_->get<ecs::transform_component>(fighter_).get_position();
        const vec3f to =
            world_->get<ecs::transform_component>(mind->get_target()).get_position() - at;
        const vec3f looks =
            world_->get<game::control_component>(fighter_).frame.look_forward_flat();
        const float32 length = std::hypot(to.x, to.z);
        if (length <= 0.0F) {
            return;
        }
        const float32 along = (looks.x * to.x + looks.z * to.z) / length;
        worst_              = std::min(worst_, along);
        starts_ += 1;
        charges_ += charged ? 1U : 0U;
    }

    [[nodiscard]] auto worst() const -> float32 {
        return worst_;
    }

    [[nodiscard]] auto starts() const -> uint32 {
        return starts_;
    }

    [[nodiscard]] auto charges() const -> uint32 {
        return charges_;
    }

private:
    ecs::world* world_;
    ecs::entity fighter_;
    uint32 swings_              = 0;
    float32 charge_left_before_ = 0.0F;
    float32 worst_              = 1.0F;
    uint32 starts_              = 0;
    uint32 charges_             = 0;
};

}  // namespace

TEST_CASE(
    "a warrior brain strikes and charges only once turned to its target", "[game][crowd][brain]"
) {
    yard place;
    auto& w        = place.world;
    auto& fighters = w.system<game::fighter_system>();
    auto& brains   = w.system<game::brain_system>();
    testing::lay_ground(place.world, yard_ground);

    const auto hero = fighters.spawn();
    fighters.become(hero, class_named("warrior"));
    w.system<game::combat_system>().resize(hero, 100000);
    stand_facing(w, hero, {0.0F, 0.0F}, {0.0F, 0.0F, -1.0F});
    brains.grant(
        hero,
        {
            .behavior = game::brain_behavior::melee,
            .melee    = {.charges_heavy = true},
            .skills   = classes_of_game().get(class_named("warrior")).brain.skills,
        }
    );
    auto& watch = w.add_system<aim_watch_system>(ecs::tick_stage::react);
    watch.watch(hero);
    for (const vec2f& at : {vec2f{-80.0F, 160.0F}, vec2f{80.0F, 200.0F}, vec2f{0.0F, 260.0F}}) {
        const auto skeleton = fighters.spawn(game::skeleton_recipe);
        w.system<game::combat_system>().resize(skeleton, 100000);
        stand_facing(w, skeleton, at, {0.0F, 0.0F, -1.0F});
        brains.grant(skeleton);
    }
    static_cast<void>(testing::wait_until(
        [&] { return watch.starts() >= 10 && watch.charges() >= 1; }, [&] { w.step(); }, 60 * 40
    ));
    INFO(
        watch.starts()
        << " starts, " << watch.charges() << " charges, worst cosine " << watch.worst()
    );
    CHECK(watch.starts() >= 10);
    CHECK(watch.charges() >= 1);
    CHECK(watch.worst() >= std::cos(math::radians(20.0F)));
}

TEST_CASE(
    "a warrior brain uses each of its abilities and dodges a heavy blow", "[game][crowd][brain]"
) {
    yard place;
    auto& w = place.world;

    SECTION("each ability in a fight against three") {
        const std::array foes{vec2f{-30.0F, 150.0F}, vec2f{0.0F, 170.0F}, vec2f{30.0F, 150.0F}};
        const auto hero = skilled_fight(place, class_named("warrior"), foes);
        const std::array wanted{
            game::ability_id::whirl,
            game::ability_id::pommel,
            game::ability_id::charge,
            game::ability_id::fury
        };
        fight_until_used(w, hero, wanted, 0);
        const auto& seen = w.system<skill_watch_system>();

        CHECK(seen.has_used(game::ability_id::whirl));
        CHECK(seen.has_used(game::ability_id::pommel));
        CHECK(seen.has_used(game::ability_id::charge));
        CHECK(seen.has_used(game::ability_id::fury));
        CHECK(game::fighter_view{w, hero}.sword().refused_count == 0);
    }

    SECTION("a dodge from a heavy blow struck close") {
        const auto hero     = skilled_fight(place, class_named("warrior"), {});
        const auto skeleton = w.system<game::fighter_system>().spawn(game::skeleton_recipe);
        w.system<game::combat_system>().resize(skeleton, 10000);
        stand_facing(w, skeleton, {0.0F, 40.0F}, {0.0F, 0.0F, -1.0F});

        const auto heavy  = client::action_bit(game::command_action::ability_1);
        auto& control     = w.system<client::local_control_system>();
        const bool dodged = testing::wait_until(
            [&] { return w.get<game::dodge_component>(hero).count >= 1; },
            [&] {
                client::input_frame frame;
                frame.tick             = w.tick_count() + 1;
                frame.look_yaw_degrees = 180.0F;
                if (frame.tick % 10 == 0) {
                    frame.held    = heavy;
                    frame.pressed = heavy;
                } else if (frame.tick % 10 == 1) {
                    frame.released = heavy;
                }
                control.submit(skeleton, frame);
                w.step();
            },
            60 * 5
        );

        CHECK(w.get<game::sword_moves_component>(skeleton).heavy_strike_count >= 1);
        CHECK(dodged);
        CHECK(game::fighter_view{w, hero}.sword().refused_count == 0);
    }
}

TEST_CASE(
    "an archer brain uses each of its abilities and dodges", "[game][crowd][brain]"
) {
    yard place;
    const std::array foes{vec2f{-20.0F, 300.0F}, vec2f{20.0F, 300.0F}};
    const auto hero = skilled_fight(place, class_named("archer"), foes);
    const std::array wanted{
        game::ability_id::volley,
        game::ability_id::pin,
        game::ability_id::backstep,
        game::ability_id::focus
    };
    fight_until_used(place.world, hero, wanted, 1);
    const auto& seen = place.world.system<skill_watch_system>();
    const game::fighter_view its{place.world, hero};

    CHECK(seen.has_used(game::ability_id::volley));
    CHECK(seen.has_used(game::ability_id::pin));
    CHECK(seen.has_used(game::ability_id::backstep));
    CHECK(seen.has_used(game::ability_id::focus));
    CHECK(place.world.get<game::dodge_component>(hero).count >= 1);
    CHECK(its.bow().refused_count == 0);
}

TEST_CASE(
    "an archer with endless arrows gets a full stack once its quiver runs dry", "[game][brain][bow]"
) {
    yard place;
    auto& w        = place.world;
    auto& fighters = w.system<game::fighter_system>();
    testing::lay_ground(place.world, yard_ground);

    const auto archer = fighters.spawn();
    w.system<game::outfit_system>().grant(archer);
    fighters.become(archer, class_named("archer"));
    stand_facing(w, archer, {0.0F, 0.0F}, {0.0F, 0.0F, 1.0F});
    const auto& bows    = w.system<game::bow_moves_system>();
    const auto& items   = w.resource<game::item_catalog>();
    const uint32 arrows = *items.arrow_kind();
    REQUIRE(bows.arrows_left(archer).has_value());
    if (const uint32 left = *bows.arrows_left(archer); left > 0) {
        REQUIRE(w.system<game::outfit_system>().spend(archer, arrows, left));
    }

    game::brain_profile mind{.behavior = game::brain_behavior::ranged};
    w.system<game::brain_system>().grant(archer, mind);
    w.step();
    CHECK(*bows.arrows_left(archer) == 0);

    mind.ranged.endless_arrows = true;
    w.system<game::brain_system>().grant(archer, mind);
    w.step();
    CHECK(*bows.arrows_left(archer) == items.kind(arrows).stack.bag);
}

TEST_CASE(
    "an archer chased by a skeleton looses every arrow at it, not where it runs",
    "[game][crowd][brain]"
) {
    yard place;
    auto& w        = place.world;
    auto& fighters = w.system<game::fighter_system>();
    auto& brains   = w.system<game::brain_system>();
    testing::lay_ground(place.world, yard_ground);

    const auto archer = fighters.spawn();
    fighters.become(archer, class_named("archer"));
    w.system<game::combat_system>().resize(archer, 10000);
    stand_facing(w, archer, {0.0F, 0.0F}, {0.0F, 0.0F, 1.0F});
    brains.grant(
        archer,
        {.behavior = game::brain_behavior::ranged,
         .skills   = classes_of_game().get(class_named("archer")).brain.skills}
    );
    const auto skeleton = fighters.spawn(game::skeleton_recipe);
    w.system<game::combat_system>().resize(skeleton, 10000);
    stand_facing(w, skeleton, {0.0F, 150.0F}, {0.0F, 0.0F, -1.0F});
    brains.grant(skeleton);

    std::set<uint32> seen;
    uint32 loosed = 0;
    uint32 astray = 0;
    for (int32 tick = 0; tick < 60 * 20; ++tick) {
        w.step();
        const vec3f to = place_of(w, skeleton) - place_of(w, archer);
        w.for_each<game::projectile_component>(
            [&](ecs::entity arrow, const game::projectile_component& shot) {
                if (shot.stuck || !seen.insert(arrow.index).second) {
                    return;
                }
                const vec3f flying    = shot.velocity;
                const float32 lengths = std::hypot(flying.x, flying.z) * std::hypot(to.x, to.z);
                if (lengths <= 0.0F) {
                    return;
                }
                ++loosed;
                const float32 along = (flying.x * to.x + flying.z * to.z) / lengths;
                astray += along < std::cos(math::radians(30.0F)) ? 1U : 0U;
            }
        );
    }
    INFO(loosed << " arrows, " << astray << " astray");
    CHECK(loosed >= 3);
    CHECK(astray == 0);
}

TEST_CASE(
    "allies dodge now and then to escape a blow, not at every threat", "[game][crowd][brain]"
) {
    const bool archer = GENERATE(false, true);
    INFO((archer ? "an archer under arrows" : "a warrior under heavy blows"));
    yard place;
    auto& w = place.world;

    const auto ally     = skilled_fight(place, class_named(archer ? "archer" : "warrior"), {});
    const auto skeleton = w.system<game::fighter_system>().spawn(
        archer ? game::skeleton_archer_recipe : game::skeleton_recipe
    );
    w.system<game::combat_system>().resize(skeleton, 100000);
    stand_facing(w, skeleton, {0.0F, archer ? 200.0F : 40.0F}, {0.0F, 0.0F, -1.0F});

    const auto blow =
        client::action_bit(archer ? game::command_action::attack : game::command_action::ability_1);
    const auto threat_at = [&](uint64 tick) {
        client::input_frame frame;
        frame.tick             = tick;
        frame.look_yaw_degrees = 180.0F;
        const uint64 period    = archer ? 90 : 10;
        const uint64 held      = archer ? 60 : 1;
        const uint64 phase     = tick % period;
        if (phase < held) {
            frame.held = blow;
        }
        if (phase == 0) {
            frame.pressed = blow;
        } else if (phase == held) {
            frame.released = blow;
        }
        return frame;
    };

    const float32 rest =
        w.get<game::brain_component>(ally).get_profile().reflexes.dodge_rest_seconds;
    const float32 fight_seconds = (rest * 2.0F) + 0.5F;
    auto& control               = w.system<client::local_control_system>();
    std::set<uint32> arrows;
    for (int32 tick = 0; tick < static_cast<int32>(fight_seconds * 60.0F); ++tick) {
        control.submit(skeleton, threat_at(w.tick_count() + 1));
        w.step();
        w.for_each<game::projectile_component>(
            [&](ecs::entity arrow, const game::projectile_component&) {
                arrows.insert(arrow.index);
            }
        );
    }

    const uint32 threats = archer ?
        static_cast<uint32>(arrows.size()) :
        w.get<game::sword_moves_component>(skeleton).heavy_strike_count;
    const uint32 dodges  = game::fighter_view{w, ally}.dodge().count;
    INFO(threats << " threats, " << dodges << " dodges");
    CHECK(dodges >= 1);
    CHECK(dodges < threats);
    CHECK(static_cast<float32>(dodges) <= fight_seconds / rest + 1.0F);
}

TEST_CASE(
    "a skeleton given the warrior's list presses nothing its moves do not hold",
    "[game][crowd][brain]"
) {
    yard place;
    auto& w = place.world;
    testing::lay_ground(place.world, yard_ground);
    auto& fighters = w.system<game::fighter_system>();

    const auto dummy = fighters.spawn();
    w.system<game::combat_system>().resize(dummy, 10000);
    stand_facing(w, dummy, {0.0F, 0.0F}, {0.0F, 0.0F, 1.0F});
    const auto skeleton = fighters.spawn(game::skeleton_recipe);
    stand_facing(w, skeleton, {0.0F, 150.0F}, {0.0F, 0.0F, -1.0F});
    w.system<game::brain_system>().grant(
        skeleton, {.skills = classes_of_game().get(class_named("warrior")).brain.skills}
    );

    for (int32 tick = 0; tick < 60 * 20; ++tick) {
        w.step();
    }
    CHECK(w.get<game::brain_component>(skeleton).get_strike_count() > 0);
    CHECK(w.get<game::brain_component>(skeleton).get_skill_count() == 0);
}

TEST_CASE(
    "five against five fight it out, and no fighter is struck by more than two at once",
    "[game][crowd][brain]"
) {
    yard place;
    auto& w = place.world;
    testing::lay_ground(place.world, yard_ground);

    auto& fighters = w.system<game::fighter_system>();
    auto& brains   = w.system<game::brain_system>();
    std::array<ecs::entity, 5> ours{};
    std::array<ecs::entity, 5> theirs{};
    for (std::size_t at = 0; at < ours.size(); ++at) {
        const bool archer   = at >= 3;
        const float32 x     = -80.0F + (40.0F * static_cast<float32>(at));
        const float32 back  = archer ? 120.0F : 0.0F;
        const auto behavior = archer ? game::brain_behavior::ranged : game::brain_behavior::melee;
        game::fighter_recipe recipe = archer ? game::skeleton_archer_recipe : game::skeleton_recipe;

        recipe.side = game::faction::players;
        ours[at]    = fighters.spawn(recipe);
        stand_facing(w, ours[at], {x, -100.0F - back}, {0.0F, 0.0F, 1.0F});
        brains.grant(ours[at], {.behavior = behavior});

        recipe.side = game::faction::undead;
        theirs[at]  = fighters.spawn(recipe);
        stand_facing(w, theirs[at], {x, 100.0F + back}, {0.0F, 0.0F, -1.0F});
        brains.grant(theirs[at], {.behavior = behavior});
    }
    auto& turns = w.add_system<turn_watch_system>(ecs::tick_stage::react);

    int32 ticks = 0;
    for (; ticks < 60 * 90 && alive(w, ours) > 0 && alive(w, theirs) > 0; ++ticks) {
        w.step();
    }
    CHECK((alive(w, ours) == 0 || alive(w, theirs) == 0));
    CHECK(turns.most_on_one() <= 2);
}

TEST_CASE(
    "a slain creature drops what its table gives and only once", "[game][drops][loot]"
) {
    yard place;
    const auto hero           = place.taker();
    game::fighter_recipe sure = game::skeleton_recipe;
    sure.kind                 = "debug";
    const auto bones          = place.world.system<game::fighter_system>().spawn(sure);
    place.world.edit<ecs::transform_component>(bones).set_position({40.0F, 0.0F, 0.0F});
    CHECK(place.world.get<game::loot_identity_component>(bones).kind == "debug");

    place.world.step();
    CHECK(place.lying().empty());

    const auto outcome = place.world.system<game::combat_system>().land({
        .attacker          = hero,
        .target            = bones,
        .action_multiplier = 1000.0F,
        .point             = {40.0F, 14.0F, 0.0F},
        .unarmed           = true,
    });
    REQUIRE(outcome.result == game::blow_result::killed);
    place.world.step();
    place.world.step();

    const auto fallen = place.lying();
    CHECK(fallen.size() >= 6);
    const auto& items = place.world.resource<game::item_catalog>();
    CHECK(std::ranges::count_if(fallen, [&](const game::item& one) {
              return items.kind(one.kind).is_worn();
          }) == 3);

    place.world.step();
    place.world.step();
    CHECK(place.lying().size() == fallen.size());
}

TEST_CASE(
    "a slain skeleton archer drops its quiver, a skeleton with a sword none", "[game][drops][loot]"
) {
    const auto arrows_from = [](const game::fighter_recipe& recipe) {
        yard place;
        const auto hero  = place.taker();
        const auto bones = place.world.system<game::fighter_system>().spawn(recipe);
        place.world.edit<ecs::transform_component>(bones).set_position({40.0F, 0.0F, 0.0F});
        place.world.step();
        const auto outcome = place.world.system<game::combat_system>().land({
            .attacker          = hero,
            .target            = bones,
            .action_multiplier = 1000.0F,
            .point             = {40.0F, 14.0F, 0.0F},
            .unarmed           = true,
        });
        REQUIRE(outcome.result == game::blow_result::killed);
        place.world.step();
        place.world.step();
        const auto& items = place.world.resource<game::item_catalog>();
        uint32 arrows     = 0;
        for (const game::item& one : place.lying()) {
            arrows += items.kind(one.kind).id == game::arrow_item ? one.count : 0;
        }
        return arrows;
    };
    const uint32 quiver = arrows_from(game::skeleton_archer_recipe);
    CHECK(quiver >= 2);
    CHECK(quiver <= 4);
    CHECK(arrows_from(game::skeleton_recipe) == 0);
}

TEST_CASE(
    "a creature with no kind drops nothing", "[game][drops][loot]"
) {
    yard place;
    const auto hero = place.taker();
    game::fighter_recipe nameless;
    nameless.side    = game::faction::undead;
    const auto other = place.world.system<game::fighter_system>().spawn(nameless);
    place.world.step();
    const auto outcome = place.world.system<game::combat_system>().land({
        .attacker          = hero,
        .target            = other,
        .action_multiplier = 1000.0F,
        .unarmed           = true,
    });
    REQUIRE(outcome.result == game::blow_result::killed);
    place.world.step();
    place.world.step();
    CHECK(place.lying().empty());
}

TEST_CASE(
    "a thing is offered only when the fighter looks at it or close beside it", "[game][drops]"
) {
    yard place;
    const auto fighter = place.taker();
    auto& interaction  = place.world.system<game::interaction_system>();
    auto seen          = looking_from(place, fighter, {0.0F, 3.0F, -20.0F});
    CHECK_FALSE(interaction.focus_of(fighter, client::to_command_frame(seen)).is_valid());

    const auto at_feet =
        place.ground().drop({8.0F, 0.0F, 0.0F}, place.thing("helmet_heavy_templar_1"));
    CHECK_FALSE(interaction.focus_of(fighter, client::to_command_frame(seen)).is_valid());

    const auto beside = place.ground().drop({6.0F, 0.0F, 30.0F}, place.thing("potion_1"));
    CHECK(interaction.focus_of(fighter, client::to_command_frame(seen)) == beside);

    const auto ahead =
        place.ground().drop({0.0F, 0.0F, 34.0F}, place.thing("helmet_heavy_templar_1"));
    CHECK(interaction.focus_of(fighter, client::to_command_frame(seen)) == ahead);

    const auto beyond =
        place.ground().drop({0.0F, 0.0F, 200.0F}, place.thing("helmet_heavy_templar_1"));
    place.ground().remove(ahead);
    place.ground().remove(beside);
    CHECK_FALSE(interaction.focus_of(fighter, client::to_command_frame(seen)).is_valid());
    CHECK(place.world.has<game::dropped_component>(beyond));
    CHECK(place.world.has<game::dropped_component>(at_feet));

    seen.aim_origin = vec3f{-12.0F, 3.0F, 0.0F};
    CHECK_FALSE(interaction.focus_of(fighter, client::to_command_frame(seen)).is_valid());
    seen.aim_origin = vec3f{8.0F, 3.0F, -20.0F};
    CHECK(interaction.focus_of(fighter, client::to_command_frame(seen)) == at_feet);
}

TEST_CASE(
    "a thing above the head is in reach as if it lay at the feet", "[game][drops]"
) {
    yard place;
    const auto fighter  = place.taker();
    auto& interaction   = place.world.system<game::interaction_system>();
    const auto seen     = looking_from(place, fighter, {0.0F, 48.0F, 0.0F});
    const float32 eye   = interaction.tuning().eye_height;
    const float32 reach = interaction.tuning().reach;

    const auto far_off = place.ground().drop({0.0F, 48.0F, reach + 5.0F}, place.thing("potion_1"));
    CHECK_FALSE(interaction.focus_of(fighter, client::to_command_frame(seen)).is_valid());

    const vec3f overhead{0.0F, 48.0F, 24.0F};
    REQUIRE(math::length(overhead) > reach);
    REQUIRE(math::length(overhead - vec3f{0.0F, eye, 0.0F}) < reach);
    const auto above = place.ground().drop(overhead, place.thing("potion_1"));
    CHECK(interaction.focus_of(fighter, client::to_command_frame(seen)) == above);
    CHECK(place.world.has<game::dropped_component>(far_off));
}

namespace {

auto carried(
    yard& place, ecs::entity fighter
) -> std::vector<game::item> {
    std::vector<game::item> found;
    for (const auto& one : place.bag_of(fighter)) {
        if (one) {
            found.push_back(*one);
        }
    }
    const auto& outfit = place.world.get<game::outfit_component>(fighter);
    for (std::size_t slot = 0; slot < game::item_slot_count; ++slot) {
        if (const auto& one = outfit.get_worn(static_cast<game::item_slot>(slot))) {
            found.push_back(*one);
        }
    }
    for (std::size_t pocket = 0; pocket < game::outfit_component::pocket_count; ++pocket) {
        if (const auto& one = outfit.get_pocket(pocket)) {
            found.push_back(*one);
        }
    }
    return found;
}

auto bag_index_of(
    yard& place, ecs::entity fighter, std::string_view id
) -> std::size_t {
    const auto& items = place.world.resource<game::item_catalog>();
    const auto bag    = place.bag_of(fighter);
    for (std::size_t index = 0; index < bag.size(); ++index) {
        if (bag[index] && items.kind(bag[index]->kind).id == id) {
            return index;
        }
    }
    FAIL("no " << id << " in the bag");
    return 0;
}

auto total(
    std::span<const game::item> things
) -> uint32 {
    uint32 sum = 0;
    for (const game::item& one : things) {
        sum += one.count;
    }
    return sum;
}

}  // namespace

TEST_CASE(
    "a fighter who dies spills the bag, the worn things and the pockets as a heap", "[game][drops]"
) {
    yard place;
    const auto hero = place.taker();
    auto& outfit    = place.world.system<game::outfit_system>();
    place.world.system<game::fighter_system>().become(hero, class_named("archer"));
    REQUIRE(outfit.give(hero, place.thing("backpack_1")) == 1);
    REQUIRE(outfit.wear(hero, bag_index_of(place, hero, "backpack_1")).has_value());
    REQUIRE(outfit.give(hero, place.thing("helmet_medium_hood_1")) == 1);
    REQUIRE(outfit.wear(hero, bag_index_of(place, hero, "helmet_medium_hood_1")).has_value());
    REQUIRE(outfit.give(hero, place.thing("potion_1", 2)) == 2);
    REQUIRE(outfit.stow(hero, bag_index_of(place, hero, "potion_1"), 0).has_value());
    REQUIRE(outfit.give(hero, place.thing("gold", 30)) == 30);
    REQUIRE(outfit.give(hero, place.thing("helmet_heavy_templar_1")) == 1);
    place.world.step();

    const auto before = carried(place, hero);
    REQUIRE(before.size() == 7);
    REQUIRE(place.bag_of(hero).size() > 8);
    CHECK(place.lying().empty());

    REQUIRE(place.world.system<game::humanoid_reaction_system>().die(hero));
    place.world.step();
    const auto fallen = place.lying();
    CHECK(fallen.size() == before.size());
    CHECK(total(fallen) == total(before));
    CHECK(carried(place, hero).empty());
    CHECK(place.bag_of(hero).size() == 8);
    CHECK_FALSE(place.world.get<game::equipment_component>(hero).has_bow());

    place.world.system<game::combat_system>().restore(hero);
    REQUIRE(place.world.system<game::humanoid_reaction_system>().revive(hero));
    place.world.step();
    CHECK(place.world.get<game::health_component>(hero).health == 60);
    CHECK(place.world.get<game::class_component>(hero).kind == class_named("archer"));

    REQUIRE(place.world.system<game::humanoid_reaction_system>().die(hero));
    place.world.step();
    place.world.step();
    CHECK(place.lying().size() == fallen.size());
}

TEST_CASE(
    "the interact action moves a lying thing into the bag", "[game][drops]"
) {
    yard place;
    const auto fighter = place.taker();
    place.world.system<client::local_control_system>().mapper().aim_from({0.0F, 12.0F, 30.0F});
    const std::array one{place.thing("helmet_heavy_templar_1")};
    const auto helmet       = place.ground().drop({0.0F, 0.0F, 8.0F}, one.front());
    const ecs::entity shown = place.world.get<game::dropped_component>(helmet).shown;
    CHECK(place.world.get<game::dropped_component>(helmet).thing.kind == one.front().kind);

    place.world.step();
    CHECK(place.count_of(fighter, "helmet_heavy_templar_1") == 0);
    REQUIRE(place.world.has<game::dropped_component>(helmet));

    place.world.system<client::local_control_system>().mapper().key(keyboard::keys::F, true);
    place.world.step();
    CHECK(place.count_of(fighter, "helmet_heavy_templar_1") == 1);
    CHECK_FALSE(place.world.has<game::dropped_component>(helmet));
    CHECK_FALSE(place.world.has<ecs::model_component>(shown));
}

TEST_CASE(
    "the interact action takes what the frame points at", "[game][drops]"
) {
    yard place;
    const auto fighter = place.taker();
    auto& mapper       = place.world.system<client::local_control_system>().mapper();
    mapper.aim_from({0.0F, 12.0F, 30.0F});
    const auto helmet =
        place.ground().drop({0.0F, 0.0F, 8.0F}, place.thing("helmet_heavy_templar_1"));
    const auto potion  = place.ground().drop({10.0F, 0.0F, 0.0F}, place.thing("potion_1"));
    const auto far_off = place.ground().drop({0.0F, 0.0F, 200.0F}, place.thing("potion_1"));
    const auto potions = place.count_of(fighter, "potion_1");
    place.world.step();
    const auto& interaction = place.world.system<game::interaction_system>();
    REQUIRE(interaction.focus_of(fighter, client::to_command_frame(mapper.peek_frame())) == helmet);

    mapper.focus_on(far_off);
    mapper.key(keyboard::keys::F, true);
    place.world.step();
    CHECK(place.world.has<game::dropped_component>(far_off));
    CHECK(place.world.has<game::dropped_component>(helmet));
    mapper.key(keyboard::keys::F, false);
    place.world.step();

    mapper.focus_on(potion);
    mapper.key(keyboard::keys::F, true);
    place.world.step();
    CHECK(place.count_of(fighter, "potion_1") == potions + 1);
    CHECK_FALSE(place.world.has<game::dropped_component>(potion));
    CHECK(place.world.has<game::dropped_component>(helmet));
}

TEST_CASE(
    "a full bag leaves what does not fit lying", "[game][drops]"
) {
    yard place;
    const auto fighter = place.taker();
    auto& outfit       = place.world.system<game::outfit_system>();
    REQUIRE(outfit.give(fighter, place.thing("cloth", 4)) == 4);
    while (place.world.get<game::inventory_component>(fighter).free_slots() > 0) {
        REQUIRE(outfit.give(fighter, place.thing("boots_heavy_1")) == 1);
    }
    const auto rest = place.ground().drop({10.0F, 0.0F, 0.0F}, place.thing("cloth", 9));
    CHECK(place.ground().pick_up(fighter, rest) == 6);
    CHECK(place.count_of(fighter, "cloth") == 10);
    REQUIRE(place.world.has<game::dropped_component>(rest));
    CHECK(place.world.get<game::dropped_component>(rest).thing.count == 3);

    const auto helmet =
        place.ground().drop({-10.0F, 0.0F, 0.0F}, place.thing("helmet_heavy_templar_1"));
    CHECK(place.ground().pick_up(fighter, helmet) == 0);
    CHECK(place.world.has<game::dropped_component>(helmet));
}

TEST_CASE(
    "several things scattered from one point lie each on its own", "[game][drops]"
) {
    yard place;
    const std::array many{
        place.thing("helmet_heavy_templar_1"), place.thing("sword_1"), place.thing("cloth", 4)
    };
    place.ground().scatter({0.0F, 50.0F, 0.0F}, many);

    uint32 lying = 0;
    std::set<uint32> kinds;
    place.world.for_each<game::dropped_component, ecs::rigid_body_component>(
        [&](
            ecs::entity, const game::dropped_component& one, const ecs::rigid_body_component& body
        ) {
            ++lying;
            kinds.insert(one.thing.kind);
            const vec3f toss = body.velocity;
            CHECK(toss.y > 0.0F);
            CHECK(std::hypot(toss.x, toss.z) > 1.0F);
        }
    );
    CHECK(lying == 3);
    CHECK(kinds.size() == 3);
}

TEST_CASE(
    "the pickup hint shows the card of the thing and whether it fits", "[game][drops]"
) {
    yard place;
    const auto fighter  = place.taker();
    const auto seen     = looking_from(place, fighter, {0.0F, 3.0F, -20.0F});
    const auto hint_for = [&] {
        const auto focus = place.world.system<game::interaction_system>().focus_of(
            fighter, client::to_command_frame(seen)
        );
        return client::read_pickup_hint(place.world, fighter, focus);
    };
    CHECK_FALSE(hint_for().shown);

    game::item rare   = place.thing("helmet_heavy_templar_1");
    rare.rarity       = game::item_rarity::rare;
    rare.armor        = 7.0F;
    const auto helmet = place.ground().drop({0.0F, 0.0F, 25.0F}, rare);
    CHECK(place.world.get<game::dropped_component>(helmet).get_rarity() == game::item_rarity::rare);
    const auto hint = hint_for();
    REQUIRE(hint.shown);
    REQUIRE(hint.thing.kind != nullptr);
    CHECK(hint.thing.kind->id == "helmet_heavy_templar_1");
    CHECK(hint.thing.made.rarity == game::item_rarity::rare);
    CHECK(hint.fits);

    std::vector<client::card_line> card;
    client::item_card_lines({}, hint.thing, hint.attribute, card);
    REQUIRE(card.size() >= 3);
    CHECK(card.front().text == "item.helmet_heavy_templar_1");
    CHECK(card.front().fill.value == client::tint_of(game::item_rarity::rare).value);
    CHECK(std::ranges::any_of(card, [](const client::card_line& line) {
        return line.text == "stat.armor 7";
    }));

    auto& outfit = place.world.system<game::outfit_system>();
    while (place.world.get<game::inventory_component>(fighter).free_slots() > 0) {
        REQUIRE(outfit.give(fighter, place.thing("boots_heavy_1")) == 1);
    }
    CHECK_FALSE(hint_for().fits);
}

TEST_CASE(
    "the effects file has a glow for each rarity above common", "[game][drops]"
) {
    yard place;
    const auto effects = client::vfx_catalog::load(
        std::string{VW_ASSET_DIR} + "/data/vfx.json", place.world.catalog()
    );
    REQUIRE(effects.has_value());
    CHECK(effects->find("loot_glow_uncommon").has_value());
    CHECK(effects->find("loot_glow_rare").has_value());
}

// см. docs/README.md
TEST_CASE(
    "a tossed thing lands, slows on the ground and comes to rest", "[game][drops]"
) {
    field place;
    const std::array one{place.thing("helmet_heavy_templar_1")};
    const auto helmet =
        place.ground().drop({40.0F, 200.0F, 24.0F}, one.front(), {120.0F, 40.0F, 0.0F});

    place.run_for(4.0F);
    REQUIRE(place.contact_of(helmet).grounded);
    const vec3f rested = place.place_of(helmet);
    CHECK(rested.x > 60.0F);
    CHECK(place.body_of(helmet).velocity.x == Catch::Approx(0.0F).margin(0.001F));

    place.run_for(1.0F);
    CHECK(place.place_of(helmet).x == Catch::Approx(rested.x).margin(0.001F));
    CHECK(place.place_of(helmet).z == Catch::Approx(rested.z).margin(0.001F));
}

TEST_CASE(
    "a thing dropped onto another comes to lie on top of it", "[game][drops]"
) {
    field place;
    const std::array one{place.thing("chestplate_heavy_templar_1")};
    const auto lower = place.ground().drop({40.0F, 200.0F, 24.0F}, one.front());
    place.run_for(2.0F);
    REQUIRE(place.contact_of(lower).grounded);
    const vec3f ground = place.place_of(lower);

    const auto upper = place.ground().drop({40.0F, 200.0F, 24.0F}, one.front());
    place.run_for(3.0F);
    REQUIRE(place.contact_of(upper).grounded);

    const float32 height = ecs::body_box_of(place.world, lower)->size.y;
    CHECK(place.place_of(lower).y == Catch::Approx(ground.y).margin(0.1F));
    CHECK(place.place_of(upper).y == Catch::Approx(ground.y + height).margin(0.5F));
    CHECK(place.place_of(upper).x == Catch::Approx(40.0F).margin(0.5F));
    CHECK(place.place_of(upper).z == Catch::Approx(24.0F).margin(0.5F));

    const vec3f settled = place.place_of(upper);
    place.run_for(1.0F);
    CHECK(place.place_of(upper).y == Catch::Approx(settled.y).margin(0.01F));
}

TEST_CASE(
    "a large thing landing off the centre of a small one tips off it", "[game][drops]"
) {
    field place;
    const auto small = place.ground().drop({40.0F, 200.0F, 24.0F}, place.thing("potion_1"));
    place.run_for(2.0F);
    REQUIRE(place.contact_of(small).grounded);
    const vec3f ground = place.place_of(small);

    const auto large =
        place.ground().drop({46.0F, 200.0F, 24.0F}, place.thing("chestplate_heavy_templar_1"));
    place.run_for(5.0F);
    REQUIRE(place.world.get<ecs::loose_body_state_component>(large).asleep);

    auto& physics        = place.world.system<ecs::physics_system>();
    const auto corners   = physics::corners_of(physics.space().box_of(physics.body_of(large)));
    const float32 lowest = std::ranges::min(corners, {}, &vec3f::y).y;
    CHECK(lowest == Catch::Approx(ground.y).margin(1.0F));
}

TEST_CASE(
    "a body standing over a lying thing only presses it out, one walking through pushes it ahead",
    "[game][drops]"
) {
    field place;
    const auto lying =
        place.ground().drop({40.0F, 200.0F, 24.0F}, place.thing("helmet_heavy_templar_1"));
    place.run_for(2.0F);
    REQUIRE(place.contact_of(lying).grounded);
    const vec3f rested = place.place_of(lying);

    const auto walker =
        place.world.create()
            .with<ecs::hierarchy_component>()
            .with<ecs::transform_component>()
            .with<ecs::spatial_component>()
            .with<ecs::rigid_body_component>()
            .with<ecs::collider_component>()
            .get_entity();
    place.world.edit<ecs::spatial_component>(walker).layer = ecs::spatial_layer::character;
    auto& physics = place.world.system<ecs::physics_system>();
    place.world.edit<ecs::collider_component>(walker).set_body(
        {10.0F, 27.0F, 10.0F}, {0.0F, 13.5F, 0.0F}
    );
    place.world.edit<ecs::transform_component>(walker).set_position(
        rested - vec3f{4.0F, 0.0F, 0.0F}
    );

    place.run_for(0.5F);
    const vec3f pressed = place.place_of(lying);
    CHECK(place.body_of(lying).velocity.x == Catch::Approx(0.0F).margin(1.0F));
    place.run_for(0.5F);
    CHECK(place.place_of(lying).x == Catch::Approx(pressed.x).margin(0.05F));

    place.world.edit<ecs::transform_component>(walker).set_position(
        pressed - vec3f{4.0F, 0.0F, 0.0F}
    );
    place.world.edit<ecs::rigid_body_component>(walker).velocity = {60.0F, 0.0F, 0.0F};
    place.run_for(0.05F);
    CHECK(place.body_of(lying).velocity.x > 20.0F);
    place.run_for(2.0F);
    CHECK(place.place_of(lying).x > pressed.x + 3.0F);
    CHECK(place.contact_of(lying).grounded);
}

TEST_CASE(
    "a body running or dashing through a lying thing drives it ahead at its own pace, not beyond",
    "[game][drops]"
) {
    for (const float32 pace : {200.0F, 600.0F}) {
        field place;
        const auto lying =
            place.ground().drop({40.0F, 200.0F, 24.0F}, place.thing("helmet_heavy_templar_1"));
        place.run_for(2.0F);
        REQUIRE(place.contact_of(lying).grounded);
        const vec3f rested = place.place_of(lying);

        const auto rusher =
            place.world.create()
                .with<ecs::hierarchy_component>()
                .with<ecs::transform_component>()
                .with<ecs::spatial_component>()
                .with<ecs::rigid_body_component>()
                .with<ecs::collider_component>()
                .get_entity();
        place.world.edit<ecs::spatial_component>(rusher).layer = ecs::spatial_layer::character;
        auto& physics = place.world.system<ecs::physics_system>();
        place.world.edit<ecs::collider_component>(rusher).set_body(
            {10.0F, 27.0F, 10.0F}, {0.0F, 13.5F, 0.0F}
        );
        place.world.edit<ecs::transform_component>(rusher).set_position(
            rested - vec3f{11.0F, 0.0F, 0.0F}
        );
        place.world.edit<ecs::rigid_body_component>(rusher).velocity = {pace, 0.0F, 0.0F};
        place.run_for(0.1F);

        INFO("pace " << pace);
        const vec3f kicked = place.body_of(lying).velocity;
        CHECK(kicked.x > 20.0F);
        CHECK(std::sqrt((kicked.x * kicked.x) + (kicked.z * kicked.z)) <= pace * 1.1F + 0.5F);
    }
}

TEST_CASE(
    "a blast throws lying things away from it, the heavy ones less", "[game][drops]"
) {
    field place;
    const auto light = place.ground().drop({60.0F, 200.0F, 24.0F}, place.thing("potion_1"));
    const auto heavy =
        place.ground().drop({20.0F, 200.0F, 24.0F}, place.thing("chestplate_heavy_templar_1"));
    place.run_for(3.0F);
    REQUIRE(place.world.get<ecs::loose_body_state_component>(light).asleep);
    const vec3f light_at = place.place_of(light);
    const vec3f heavy_at = place.place_of(heavy);

    const vec3f blast{40.0F, light_at.y + 2.0F, 24.0F};
    place.world.system<ecs::physics_system>().push_around(blast, 48.0F, 160.0F);
    place.tick();
    place.tick();
    const vec3f light_kick = place.body_of(light).velocity;
    const vec3f heavy_kick = place.body_of(heavy).velocity;
    CHECK(light_kick.x > 10.0F);
    CHECK(heavy_kick.x < -1.0F);
    CHECK(std::abs(heavy_kick.x) < std::abs(light_kick.x));
    place.run_for(3.0F);
    CHECK(place.place_of(light).x > light_at.x + 2.0F);
    CHECK(place.place_of(heavy).x < heavy_at.x);
}

TEST_CASE(
    "a fighter's parts and weapon stand in physics as driven bodies that things meet",
    "[game][drops]"
) {
    field place;
    const auto fighter = place.world.system<game::fighter_system>().spawn();
    place.world.system<game::fighter_system>().become(fighter, class_named("warrior"));
    place.world.edit<ecs::transform_component>(fighter).set_position({40.0F, 200.0F, 24.0F});
    place.run_for(2.0F);

    const auto& physics = place.world.system<ecs::physics_system>();
    const vec3f at      = place.world.get<ecs::transform_component>(fighter).get_position();
    std::vector<physics::body_id> found;
    static_cast<void>(physics.space().overlap(
        nullptr,
        physics::upright_box(at - vec3f{40.0F, 10.0F, 40.0F}, at + vec3f{40.0F, 60.0F, 40.0F}),
        place.world.resource<game::game_layers>().limb,
        found
    ));
    CHECK(found.size() >= 7);
    for (const auto body : found) {
        CHECK(physics.space().motion_of(body) == physics::body_motion::driven);
    }

    REQUIRE(place.world.system<game::humanoid_reaction_system>().die(fighter));
    place.run_for(0.5F);
    static_cast<void>(physics.space().overlap(
        nullptr,
        physics::upright_box(at - vec3f{40.0F, 10.0F, 40.0F}, at + vec3f{40.0F, 60.0F, 40.0F}),
        place.world.resource<game::game_layers>().limb,
        found
    ));
    CHECK(found.empty());
}

namespace {

auto walk_for(
    field& place, std::span<const std::pair<ecs::entity, float32>> paces, float32 seconds
) -> void {
    auto& physics = place.world.system<ecs::physics_system>();
    for (float32 elapsed = 0.0F; elapsed < seconds; elapsed += tick_seconds) {
        for (const auto& [body, pace] : paces) {
            place.world.edit<ecs::rigid_body_component>(body).velocity = {
                pace, place.body_of(body).velocity.y, 0.0F
            };
        }
        place.tick();
    }
}

}  // namespace

TEST_CASE(
    "a collider is a body for physics only while it has a solid box", "[game][crowd]"
) {
    field place;
    const auto ent =
        place.world.create()
            .with<ecs::hierarchy_component>()
            .with<ecs::transform_component>()
            .with<ecs::spatial_component>()
            .with<ecs::collider_component>()
            .get_entity();
    auto& physics = place.world.system<ecs::physics_system>();
    place.world.edit<ecs::collider_component>(ent).add_box(
        {.name = "blade", .layers = place.world.resource<game::game_layers>().hitbox}
    );
    place.run_for(0.1F);
    CHECK_FALSE(physics.space().contains(physics.body_of(ent)));

    place.world.edit<ecs::collider_component>(ent).set_body({2.0F, 2.0F, 2.0F}, {0.0F, 1.0F, 0.0F});
    place.run_for(0.1F);
    CHECK(physics.space().contains(physics.body_of(ent)));

    place.world.edit<ecs::collider_component>(ent).remove_box(ecs::collider_component::body_name);
    place.run_for(0.1F);
    CHECK_FALSE(physics.space().contains(physics.body_of(ent)));
}

TEST_CASE(
    "two walkers meeting head on stop against each other, neither passes through", "[game][crowd]"
) {
    field place;
    const auto left  = place.walker({0.0F, 200.0F, 24.0F});
    const auto right = place.walker({60.0F, 200.0F, 24.0F});
    place.run_for(1.5F);
    const std::array paces{std::pair{left, 60.0F}, std::pair{right, -60.0F}};
    walk_for(place, paces, 2.0F);
    CHECK(place.place_of(right).x - place.place_of(left).x >= 9.5F);
    CHECK(place.place_of(left).x > 10.0F);
    CHECK(place.place_of(right).x < 50.0F);
}

TEST_CASE(
    "a walker pushing a standing one moves it along", "[game][crowd]"
) {
    field place;
    const auto pusher   = place.walker({0.0F, 200.0F, 24.0F});
    const auto standing = place.walker({20.0F, 200.0F, 24.0F});
    place.run_for(1.5F);
    const float32 stood = place.place_of(standing).x;
    const std::array paces{std::pair{pusher, 60.0F}};
    walk_for(place, paces, 1.5F);
    CHECK(place.place_of(standing).x > stood + 10.0F);
    CHECK(place.place_of(standing).x - place.place_of(pusher).x >= 9.5F);
}

TEST_CASE(
    "the heavier of two walkers meeting head on gives less ground", "[game][crowd]"
) {
    field place;
    const auto heavy                                        = place.walker({0.0F, 200.0F, 24.0F});
    const auto light                                        = place.walker({60.0F, 200.0F, 24.0F});
    place.world.edit<ecs::rigid_body_component>(heavy).mass = 180.0F;
    place.world.edit<ecs::rigid_body_component>(light).mass = 60.0F;
    place.run_for(1.5F);
    const std::array paces{std::pair{heavy, 60.0F}, std::pair{light, -60.0F}};
    walk_for(place, paces, 2.0F);
    const float32 met = (place.place_of(heavy).x + place.place_of(light).x) * 0.5F;
    CHECK(met > 45.0F);
    CHECK(place.place_of(light).x - place.place_of(heavy).x >= 9.5F);
}

TEST_CASE(
    "a walker that strikes leans in and does not shove", "[game][crowd]"
) {
    field place;
    const auto striker  = place.walker({0.0F, 200.0F, 24.0F});
    const auto standing = place.walker({20.0F, 200.0F, 24.0F});
    place.run_for(1.5F);
    const float32 stood                                          = place.place_of(standing).x;
    place.world.edit<ecs::rigid_body_component>(striker).shoving = false;
    const std::array paces{std::pair{striker, 60.0F}};
    walk_for(place, paces, 1.5F);
    CHECK(place.place_of(standing).x == Catch::Approx(stood).margin(0.5F));
    CHECK(place.place_of(standing).x - place.place_of(striker).x >= 9.5F);
}

TEST_CASE(
    "a body pushed against a wall stays out of the wall", "[game][crowd]"
) {
    field place;
    const auto pusher   = place.walker({0.0F, 200.0F, 24.0F});
    const auto standing = place.walker({20.0F, 200.0F, 24.0F});
    place.run_for(1.5F);
    auto& grid        = *place.world.system<ecs::world_grid_system>().grid();
    const int32 units = grid.world_units_per_voxel();
    const int32 floor =
        static_cast<int32>(std::floor(place.place_of(standing).y / static_cast<float32>(units)));
    const int32 wall = 40 / units;
    static_cast<void>(
        grid.fill_voxels({wall, floor, 0}, {wall + 1, floor + 6, 6}, color_ids::gray[8])
    );
    place.tick();

    const std::array paces{std::pair{pusher, 60.0F}};
    walk_for(place, paces, 2.0F);
    const float32 face = static_cast<float32>(wall * units);
    CHECK(place.place_of(standing).x + 5.0F <= face + 0.5F);
    CHECK(place.place_of(standing).x - place.place_of(pusher).x >= 9.5F);
}

TEST_CASE(
    "a walker stands on another one's head", "[game][crowd]"
) {
    field place;
    const auto below = place.walker({40.0F, 200.0F, 24.0F});
    place.run_for(1.5F);
    const vec3f under = place.place_of(below);
    const auto above  = place.walker(under + vec3f{0.0F, 40.0F, 0.0F});
    place.run_for(1.5F);
    CHECK(place.place_of(above).y == Catch::Approx(under.y + 27.0F).margin(1.0F));
    CHECK(place.place_of(below).y == Catch::Approx(under.y).margin(0.5F));
    CHECK(place.contact_of(above).grounded);
}

TEST_CASE(
    "a dropped thing faces one of four quarter turns", "[game][drops]"
) {
    yard place;
    const std::array one{place.thing("sword_1")};
    std::set<int32> seen;
    for (uint32 made = 0; made < 40; ++made) {
        const auto dropped      = place.ground().drop({0.0F, 50.0F, 0.0F}, one.front());
        const ecs::entity shown = place.world.get<game::dropped_component>(dropped).shown;
        const mat4f turned =
            math::rotation_matrix(place.world.get<ecs::transform_component>(shown).get_rotation());
        const vec3f blade = turned * vec3f{0.0F, 1.0F, 0.0F};
        CHECK(std::abs(blade.y) < 0.01F);
        seen.insert(
            (static_cast<int32>(std::lround(blade.x)) * 2) +
            static_cast<int32>(std::lround(blade.z))
        );
        const auto& box = ecs::body_box_of(place.world, dropped)->size;
        CHECK(std::max(box.x, box.z) == Catch::Approx(27.0F).margin(0.1F));
        place.ground().remove(dropped);
    }
    CHECK(seen.size() == 4);
}

TEST_CASE(
    "a thing lies as its own model, and what has none as the loot bag", "[game][drops]"
) {
    yard place;
    const auto helmet =
        place.ground().drop({0.0F, 50.0F, 0.0F}, place.thing("helmet_heavy_templar_1"));
    REQUIRE(helmet.is_valid());
    CHECK(
        place.model_of(helmet).id() ==
        place.assets.get_model("p_helmet_heavy_templar_1", "root").id()
    );

    const auto sword = place.ground().drop({20.0F, 50.0F, 0.0F}, place.thing("sword_1"));
    CHECK(place.model_of(sword).id() == place.assets.get_model("p_sword", "root").id());

    const auto cloth = place.ground().drop({40.0F, 50.0F, 0.0F}, place.thing("cloth", 7));
    CHECK(place.world.get<game::dropped_component>(cloth).thing.count == 7);
    CHECK(place.model_of(cloth).id() == place.assets.get_model("p_loot_bag", "root").id());

    const auto sheaf = place.ground().drop({60.0F, 50.0F, 0.0F}, place.thing("arrows", 12));
    CHECK(place.model_of(sheaf).id() == place.assets.get_model("p_arrow", "root").id());

    CHECK_FALSE(place.ground().drop({0.0F, 0.0F, 0.0F}, place.thing("cloth", 0)).is_valid());
}

TEST_CASE(
    "a dropped thing rests its model on the ground point and meets things, furniture and bodies",
    "[game][drops]"
) {
    yard place;
    for (const std::string_view id :
         {"sword_1", "helmet_heavy_templar_1", "backpack_1", "chestplate_heavy_templar_1"}) {
        INFO(id);
        const std::array one{place.thing(id)};
        const auto dropped =
            place.ground().drop({10.0F, 30.0F, -5.0F}, one.front(), {0.0F, 20.0F, 0.0F});

        const auto& box  = place.world.get<ecs::collider_component>(dropped);
        const auto& body = *box.body();
        CHECK_FALSE(box.passable);
        CHECK(
            box.collides_with ==
            (ecs::spatial_layer::prop | ecs::spatial_layer::fixture |
             ecs::spatial_layer::character | place.world.resource<game::game_layers>().limb)
        );
        CHECK(place.world.has<ecs::loose_body_component>(dropped));
        CHECK(body.position.y == Catch::Approx(body.size.y * 0.5F));
        CHECK(
            place.world.get<ecs::rigid_body_component>(dropped).velocity.y == Catch::Approx(20.0F)
        );

        place.world.system<ecs::transform_system>().update(0.0F);
        const ecs::entity shown = place.world.get<game::dropped_component>(dropped).shown;
        const auto& placed      = place.world.get<ecs::transform_component>(shown);
        const auto& model       = place.world.get<ecs::model_component>(shown);
        const vec3i size        = model.read().size();
        const mat4f whole = ecs::model_matrix(ecs::world_matrix_of(place.world, shown), model);
        float32 lowest    = 1.0e9F;
        vec3f middle{0.0F, 0.0F, 0.0F};
        for (uint32 corner = 0; corner < 8; ++corner) {
            const vec3f at = whole *
                vec3f{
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

TEST_CASE(
    "a removed drop leaves nothing behind", "[game][drops]"
) {
    yard place;
    const std::array one{place.thing("helmet_heavy_templar_1")};
    const auto dropped      = place.ground().drop({0.0F, 50.0F, 0.0F}, one.front());
    const ecs::entity shown = place.world.get<game::dropped_component>(dropped).shown;
    place.ground().remove(dropped);
    CHECK_FALSE(place.world.has<game::dropped_component>(dropped));
    CHECK_FALSE(place.world.has<ecs::model_component>(shown));
}

TEST_CASE(
    "a chest rolls what it holds when it is first opened, and only then", "[game][drops]"
) {
    yard place;
    const auto [chest, lid] = place.chest();
    const auto opener       = place.taker();
    CHECK(place.held_in(chest).empty());
    CHECK_FALSE(place.world.get<game::chest_component>(chest).opened);
    CHECK(place.world.has<game::interactable_component>(chest));
    CHECK(place.world.get<ecs::spatial_component>(chest).layer == ecs::spatial_layer::fixture);

    ecs::tick_event_cursor opened;
    REQUIRE(place.chests().open(opener, chest));
    const auto first  = place.held_in(chest);
    const auto& items = place.world.resource<game::item_catalog>();
    const auto has    = [&](std::string_view id) {
        return std::ranges::any_of(first, [&](const game::item& one) {
            return items.kind(one.kind).id == id;
        });
    };
    CHECK(has("leather"));
    CHECK(has("iron"));
    CHECK(has("wood"));
    const auto worn = std::ranges::count_if(first, [&](const game::item& one) {
        return items.kind(one.kind).is_worn();
    });
    CHECK(worn >= 1);
    CHECK(worn <= 2);
    const auto opens = place.world.tick_events<game::tick_chest_open>(opened);
    REQUIRE(opens.size() == 1);
    CHECK(opens.front().opener == opener);
    CHECK(opens.front().chest == chest);

    REQUIRE(place.chests().open(opener, chest));
    CHECK(place.held_in(chest).size() == first.size());
    CHECK(place.lying().empty());
}

TEST_CASE(
    "a cache holds one piece of gear, materials and gold", "[game][drops]"
) {
    yard place;
    const auto [chest, lid] = place.chest("cache");
    REQUIRE(place.chests().open(place.taker(), chest));
    const auto held   = place.held_in(chest);
    const auto& items = place.world.resource<game::item_catalog>();
    const auto count  = [&](std::string_view id) {
        return std::ranges::count_if(held, [&](const game::item& one) {
            return items.kind(one.kind).id == id;
        });
    };
    CHECK(std::ranges::count_if(held, [&](const game::item& one) {
              return items.kind(one.kind).is_worn();
          }) == 1);
    CHECK(count("gold") == 1);
    CHECK(count("leather") == 1);
    CHECK(count("iron") == 1);
    CHECK(count("spark") == 0);
}

TEST_CASE(
    "the lid of a chest lifts its front edge while open and comes down when closed", "[game][drops]"
) {
    yard place;
    const auto [chest, lid]    = place.chest();
    const quat rest            = place.world.get<ecs::transform_component>(lid).get_rotation();
    constexpr float32 opens_by = 70.0F;
    const auto front_height    = [&] {
        const mat4f turned =
            math::rotation_matrix(place.world.get<ecs::transform_component>(lid).get_rotation());
        return (turned * vec3f{0.0F, 0.0F, 10.0F}).y;
    };
    REQUIRE(place.chests().open(place.taker(), chest));
    const auto turned = [&] {
        const quat now = place.world.get<ecs::transform_component>(lid).get_rotation();
        return std::abs((now.x * rest.x) + (now.y * rest.y) + (now.z * rest.z) + (now.w * rest.w));
    };
    for (int32 tick = 0; tick < 3; ++tick) {
        place.world.step();
    }
    const float32 early = turned();
    CHECK(early < 1.0F);
    for (int32 tick = 0; tick < 120; ++tick) {
        place.world.step();
    }
    const float32 late = turned();
    CHECK(late < early);
    CHECK(late == Catch::Approx(std::cos(math::radians(opens_by * 0.5F))).margin(0.01F));
    CHECK(front_height() == Catch::Approx(10.0F * std::sin(math::radians(opens_by))).margin(0.05F));
    place.world.step();
    CHECK(turned() == Catch::Approx(late));

    place.chests().close(chest);
    CHECK_FALSE(place.world.get<game::chest_component>(chest).opened);
    for (int32 tick = 0; tick < 120; ++tick) {
        place.world.step();
    }
    CHECK(turned() == Catch::Approx(1.0F).margin(0.0001F));
    CHECK(front_height() == Catch::Approx(0.0F).margin(0.01F));
}

TEST_CASE(
    "things move between the bag and an open chest both ways, into the chosen cell", "[game][drops]"
) {
    yard place;
    const auto [chest, lid] = place.chest();
    const auto fighter      = place.taker();
    REQUIRE(place.chests().open(fighter, chest));
    const auto& contents = place.world.get<game::chest_component>(chest).contents;
    REQUIRE(contents[0].has_value());
    const game::item first = *contents[0];

    CHECK(place.chests().take(fighter, chest, 0, 4) == first.count);
    CHECK_FALSE(contents[0].has_value());
    REQUIRE(place.bag_of(fighter)[4].has_value());
    CHECK(place.bag_of(fighter)[4]->kind == first.kind);

    CHECK(place.chests().store(fighter, 4, chest, 7) == first.count);
    CHECK_FALSE(place.bag_of(fighter)[4].has_value());
    REQUIRE(contents[7].has_value());
    CHECK(contents[7]->kind == first.kind);

    REQUIRE(place.chests().shift(chest, 7, 0));
    CHECK(contents[0].has_value());
    CHECK_FALSE(contents[7].has_value());
    CHECK(place.chests().take(fighter, chest, 7) == 0);
}

TEST_CASE(
    "a thing let go outside the windows is tossed ahead of the one who carried it", "[game][drops]"
) {
    yard place;
    const auto fighter = place.taker({100.0F, 0.0F, 100.0F});
    REQUIRE(
        place.world.system<game::outfit_system>().give(
            fighter, place.thing("helmet_heavy_templar_1")
        ) == 1
    );

    game::inventory_choice chosen;
    chosen.what = game::inventory_choice::kind::throw_away;
    chosen.from = {.where = game::inventory_cell::place::bag, .index = 0};
    REQUIRE(
        game::apply_inventory_choice(place.world, fighter, ecs::invalid_entity, chosen).has_value()
    );
    CHECK_FALSE(place.bag_of(fighter)[0].has_value());
    const auto lying = place.lying();
    REQUIRE(lying.size() == 1);
    place.world.for_each<game::dropped_component, ecs::transform_component>(
        [&](ecs::entity, const game::dropped_component&, const ecs::transform_component& placed) {
            const vec3f gap = placed.get_position() - vec3f{100.0F, 0.0F, 100.0F};
            CHECK(
                std::sqrt((gap.x * gap.x) + (gap.z * gap.z)) == Catch::Approx(14.0F).margin(0.5F)
            );
        }
    );
}

TEST_CASE(
    "a thing let go out of an open chest is tossed ahead of the one who opened it", "[game][drops]"
) {
    yard place;
    const auto [chest, lid] = place.chest();
    const auto fighter      = place.taker();
    REQUIRE(place.chests().open(fighter, chest));
    const auto& contents = place.world.get<game::chest_component>(chest).contents;
    REQUIRE(contents[0].has_value());
    const game::item first   = *contents[0];
    const std::size_t before = place.lying().size();

    game::inventory_choice chosen;
    chosen.what = game::inventory_choice::kind::throw_away;
    chosen.from = {.where = game::inventory_cell::place::chest, .index = 0};
    REQUIRE(game::apply_inventory_choice(place.world, fighter, chest, chosen).has_value());
    CHECK_FALSE(contents[0].has_value());
    const auto lying = place.lying();
    REQUIRE(lying.size() == before + 1);
    CHECK(lying.back().kind == first.kind);
    CHECK(std::ranges::none_of(place.bag_of(fighter), [](const auto& cell) {
        return cell.has_value();
    }));
}

TEST_CASE(
    "a thing let onto a worn slot it does not fit is refused and stays", "[game][drops]"
) {
    yard place;
    const auto fighter = place.taker();
    REQUIRE(place.world.system<game::outfit_system>().give(fighter, place.thing("cloth", 3)) == 3);
    game::inventory_choice chosen;
    chosen.what = game::inventory_choice::kind::move;
    chosen.from = {.where = game::inventory_cell::place::bag, .index = 0};
    chosen.to   = {
          .where = game::inventory_cell::place::worn,
          .index = std::to_underlying(game::item_slot::head)
    };
    const auto done =
        game::apply_inventory_choice(place.world, fighter, ecs::invalid_entity, chosen);
    REQUIRE_FALSE(done.has_value());
    CHECK(done.error() == game::wear_refusal::not_worn);
    CHECK(place.count_of(fighter, "cloth") == 3);
}

TEST_CASE(
    "a chest covers its lid with a solid box, stops a walker and holds one standing on it",
    "[game][drops]"
) {
    field place;
    const auto chest   = place.settled_chest({40.0F, 200.0F, 24.0F});
    const vec3f ground = place.place_of(chest);
    CHECK(ground.y == Catch::Approx(place.floor_at(40.0F, 24.0F)));
    CHECK_FALSE(place.world.has<ecs::rigid_body_component>(chest));
    const auto& box = place.world.get<ecs::collider_component>(chest);
    REQUIRE(box.body() != nullptr);
    CHECK((box.body()->layers & ecs::spatial_layer::solid) != 0);
    CHECK(box.body()->size.x == Catch::Approx(15.0F));
    CHECK(box.body()->size.y == Catch::Approx(11.0F));
    CHECK(box.body()->size.z == Catch::Approx(11.0F));

    const auto walker = place.walker(ground - vec3f{30.0F, 0.0F, 0.0F});
    auto& physics     = place.world.system<ecs::physics_system>();
    for (float32 elapsed = 0.0F; elapsed < 1.5F; elapsed += tick_seconds) {
        place.world.edit<ecs::rigid_body_component>(walker).velocity = {
            60.0F, place.body_of(walker).velocity.y, 0.0F
        };
        place.tick();
    }
    CHECK(place.place_of(walker).x == Catch::Approx(ground.x - 12.5F).margin(0.5F));
    CHECK(place.place_of(chest).x == Catch::Approx(ground.x));

    place.world.edit<ecs::transform_component>(walker).set_position(
        ground + vec3f{0.0F, 14.0F, 0.0F}
    );
    place.world.edit<ecs::rigid_body_component>(walker).velocity = {0.0F, 0.0F, 0.0F};
    place.run_for(1.0F);
    CHECK(place.place_of(walker).y == Catch::Approx(ground.y + 11.0F).margin(1.0F));
    CHECK(place.contact_of(walker).grounded);
}

TEST_CASE(
    "a walker falling from high onto a chest lands on its lid and stands there still",
    "[game][drops]"
) {
    field place;
    const auto chest   = place.settled_chest({40.0F, 200.0F, 24.0F});
    const vec3f ground = place.place_of(chest);
    const auto walker  = place.walker(ground + vec3f{0.0F, 300.0F, 0.0F});
    place.run_for(2.0F);
    REQUIRE(place.place_of(walker).y == Catch::Approx(ground.y + 11.0F).margin(1.0F));

    for (float32 elapsed = 0.0F; elapsed < 1.0F; elapsed += tick_seconds) {
        place.tick();
        CHECK(place.place_of(walker).y == Catch::Approx(ground.y + 11.0F).margin(1.0F));
        CHECK(place.contact_of(walker).grounded);
    }
    CHECK(place.place_of(walker).x == Catch::Approx(ground.x).margin(0.5F));
}

TEST_CASE(
    "a walker on a chest lid walks off its edge and comes down to the ground", "[game][drops]"
) {
    field place;
    const auto chest   = place.settled_chest({40.0F, 200.0F, 24.0F});
    const vec3f ground = place.place_of(chest);
    const auto walker  = place.walker(ground + vec3f{0.0F, 14.0F, 0.0F});
    place.run_for(1.0F);
    REQUIRE(place.contact_of(walker).grounded);

    auto& physics = place.world.system<ecs::physics_system>();
    for (float32 elapsed = 0.0F; elapsed < 1.0F; elapsed += tick_seconds) {
        place.world.edit<ecs::rigid_body_component>(walker).velocity = {
            60.0F, place.body_of(walker).velocity.y, 0.0F
        };
        place.tick();
    }
    place.run_for(1.0F);
    CHECK(place.place_of(walker).x > ground.x + 20.0F);
    CHECK(
        place.place_of(walker).y ==
        Catch::Approx(place.floor_at(place.place_of(walker).x, 24.0F)).margin(1.0F)
    );
    CHECK(place.contact_of(walker).grounded);
}

TEST_CASE(
    "a thing thrown onto a chest lies on its lid", "[game][drops]"
) {
    field place;
    const auto chest   = place.settled_chest({40.0F, 200.0F, 24.0F});
    const vec3f ground = place.place_of(chest);
    const auto thing   = place.ground().drop(
        ground + vec3f{0.0F, 50.0F, 0.0F}, place.thing("helmet_heavy_templar_1")
    );
    place.run_for(3.0F);
    CHECK(place.contact_of(thing).grounded);
    CHECK(place.place_of(thing).y == Catch::Approx(ground.y + 11.0F).margin(1.0F));
}

TEST_CASE(
    "a chest breaks when the ground under it is gone, spills what it held, and what lay on it "
    "falls",
    "[game][drops]"
) {
    field place;
    const auto chest   = place.settled_chest({40.0F, 200.0F, 24.0F});
    const vec3f ground = place.place_of(chest);
    const auto opener  = place.taker(ground + vec3f{-60.0F, 0.0F, 0.0F});
    REQUIRE(place.chests().open(opener, chest));
    place.chests().close(chest);
    const std::size_t held = place.held_in(chest).size();
    const auto thing       = place.ground().drop(
        ground + vec3f{0.0F, 30.0F, 0.0F}, place.thing("helmet_heavy_templar_1")
    );
    place.run_for(2.0F);
    REQUIRE(place.place_of(thing).y == Catch::Approx(ground.y + 11.0F).margin(1.0F));

    auto& grid             = *place.world.system<ecs::world_grid_system>().grid();
    const int32 voxel_size = grid.world_units_per_voxel();
    const auto cell        = [&](float32 units) {
        return static_cast<int32>(std::floor(units / static_cast<float32>(voxel_size)));
    };
    for (int32 x = cell(ground.x - 8.0F); x <= cell(ground.x + 8.0F); ++x) {
        for (int32 z = cell(ground.z - 6.0F); z <= cell(ground.z + 6.0F); ++z) {
            grid.set_voxel(
                {x * voxel_size, cell(ground.y - 1.0F) * voxel_size, z * voxel_size}, color_ids::air
            );
        }
    }
    place.run_for(2.0F);
    CHECK_FALSE(place.world.registry().alive(chest));
    CHECK(place.lying().size() == held + 1);
    CHECK(place.place_of(thing).y < ground.y);
}

TEST_CASE(
    "a known empty column change wakes a sleeping body above the zero chunk",
    "[game][drops][physics]"
) {
    yard place;
    auto& grid_system = place.world.system<ecs::world_grid_system>();
    grid_system.set_grid(std::make_unique<ecs::world_grid>(place.world, 8));
    auto& grid = *grid_system.grid();
    auto model = vw::content::model_draft::create({64, 64, 64});
    for (int32 z = 0; z < 64; ++z) {
        for (int32 x = 0; x < 64; ++x) {
            REQUIRE(model->set_voxel({x, 0, z}, color_ids::gray[8]));
        }
    }
    static_cast<void>(grid.place_chunk(
        {0, 2, 0},
        std::make_shared<vw::content::chunk_volume>(
            place.world.system<ecs::model_system>().publish_static(std::move(*model)).value()
        )
    ));
    grid.register_column({0, 0}, {2});
    grid.register_column({1, 0}, {});
    grid.register_column({2, 0}, {});
    const auto thing =
        place.ground().drop({508.0F, 1080.0F, 24.0F}, place.thing("helmet_heavy_templar_1"));
    place.world.edit<ecs::collider_component>(thing).set_body(
        {16.0F, 8.0F, 16.0F}, {0.0F, 4.0F, 0.0F}
    );
    const auto tick = [&] { place.world.step(); };
    for (int32 frame = 0; frame < 240; ++frame) {
        tick();
    }
    REQUIRE(place.world.get<ecs::loose_body_state_component>(thing).asleep);
    REQUIRE(place.world.get<ecs::transform_component>(thing).get_position().y > 1024.0F);
    REQUIRE(grid.chunk_count() == 1);

    grid.unload_column({2, 0});
    grid.register_column({2, 0}, {});
    tick();
    CHECK(place.world.get<ecs::loose_body_state_component>(thing).asleep);

    const uint64 before = grid.occupancy_serial();
    grid.unload_column({1, 0});
    grid.register_column({1, 0}, {});
    const auto changes = grid.occupancy_changes_since(before);
    REQUIRE(changes.has_value());
    REQUIRE(changes->size() == 2);
    REQUIRE(std::ranges::all_of(*changes, [](const ecs::occupancy_change& change) {
        return change.whole_column;
    }));
    tick();
    CHECK_FALSE(place.world.get<ecs::loose_body_state_component>(thing).asleep);
}

TEST_CASE(
    "a thing asleep on the ground falls when the ground under it is dug", "[game][drops]"
) {
    field place;
    const auto thing =
        place.ground().drop({40.0F, 200.0F, 24.0F}, place.thing("helmet_heavy_templar_1"));
    place.run_for(4.0F);
    REQUIRE(place.world.get<ecs::loose_body_state_component>(thing).asleep);
    const vec3f ground = place.place_of(thing);

    auto& grid             = *place.world.system<ecs::world_grid_system>().grid();
    const int32 voxel_size = grid.world_units_per_voxel();
    const auto cell        = [&](float32 units) {
        return static_cast<int32>(std::floor(units / static_cast<float32>(voxel_size)));
    };
    grid.fill_voxels(
        {cell(ground.x - 12.0F), cell(ground.y - 1.0F) - 2, cell(ground.z - 12.0F)},
        {cell(ground.x + 12.0F), cell(ground.y - 1.0F), cell(ground.z + 12.0F)},
        color_ids::air
    );
    place.run_for(1.0F);
    CHECK(place.place_of(thing).y < ground.y - static_cast<float32>(voxel_size));
}

TEST_CASE(
    "a particle lies on a chest lid and falls when the chest breaks", "[game][drops]"
) {
    field place;
    const auto chest   = place.settled_chest({40.0F, 200.0F, 24.0F});
    const vec3f ground = place.place_of(chest);
    auto& pool         = place.world.system<gfx::particle_system>().pool();
    const auto spark   = pool.add_recipe({.seconds = 10.0F, .size = 1.0F});
    pool.spawn(spark, {.position = ground + vec3f{0.0F, 30.0F, 0.0F}});
    uint32 slot = 0;
    while (!pool.is_alive(slot)) {
        ++slot;
    }
    place.run_for(1.0F);
    REQUIRE(pool.position(slot).y == Catch::Approx(ground.y + 11.5F).margin(0.2F));

    auto& grid             = *place.world.system<ecs::world_grid_system>().grid();
    const int32 voxel_size = grid.world_units_per_voxel();
    const auto cell        = [&](float32 units) {
        return static_cast<int32>(std::floor(units / static_cast<float32>(voxel_size)));
    };
    grid.fill_voxels(
        {cell(ground.x - 8.0F), cell(ground.y - 1.0F), cell(ground.z - 6.0F)},
        {cell(ground.x + 8.0F), cell(ground.y - 1.0F), cell(ground.z + 6.0F)},
        color_ids::air
    );
    place.run_for(1.0F);
    CHECK_FALSE(place.world.registry().alive(chest));
    CHECK(pool.position(slot).y < ground.y + 1.0F);
}

// см. docs/architecture/world.md#мировая-сетка
TEST_CASE(
    "a fixture smaller than a cell and one wider than two cells meet bodies by their own box",
    "[game][drops]"
) {
    field place;
    const auto small  = place.fixture(44.0F, 28.0F, {4.0F, 6.0F, 4.0F});
    const vec3f post  = place.place_of(small);
    const auto walker = place.walker(post - vec3f{30.0F, 0.0F, 0.0F});
    auto& physics     = place.world.system<ecs::physics_system>();
    for (float32 elapsed = 0.0F; elapsed < 1.5F; elapsed += tick_seconds) {
        place.world.edit<ecs::rigid_body_component>(walker).velocity = {
            60.0F, place.body_of(walker).velocity.y, 0.0F
        };
        place.tick();
    }
    CHECK(place.place_of(walker).x == Catch::Approx(post.x - 7.0F).margin(0.5F));

    const auto wide  = place.fixture(124.0F, 28.0F, {20.0F, 6.0F, 20.0F});
    const vec3f base = place.place_of(wide);
    const auto thing =
        place.ground().drop(base + vec3f{0.0F, 30.0F, 0.0F}, place.thing("helmet_heavy_templar_1"));
    place.run_for(2.0F);
    CHECK(place.contact_of(thing).grounded);
    CHECK(place.place_of(thing).y == Catch::Approx(base.y + 6.0F).margin(1.0F));
}

TEST_CASE(
    "a path that ran straight goes around a chest set down across it", "[game][drops][path]"
) {
    field place;
    const auto& grid = *place.world.system<ecs::world_grid_system>().grid();
    game::path_search search;
    const game::walker_shape walker;
    const vec3f from{-40.0F, place.floor_at(-40.0F, 24.0F), 24.0F};
    const vec3f to{120.0F, place.floor_at(120.0F, 24.0F), 24.0F};
    REQUIRE(search.walks_straight(grid, walker, from, to));

    static_cast<void>(place.settled_chest({40.0F, 200.0F, 24.0F}));
    CHECK_FALSE(search.walks_straight(grid, walker, from, to));
    std::vector<vec3f> path;
    REQUIRE(search.find(grid, walker, from, to, path) == game::path_outcome::reached);
    for (const vec3f& step : path) {
        CHECK((std::abs(step.x - 40.0F) > 7.5F || std::abs(step.z - 24.0F) > 5.5F));
    }
}

namespace {

struct butts : field {
    vw::content::model shaft;
    float32 height = 0.0F;

    butts() {
        world.system<game::projectile_system>().tuning().gravity_scale = 0.0F;
        auto draft = vw::content::model_draft::create({1, 1, 8}).value();
        draft.fill(color_ids::brown[5]).value();
        draft.set_pivot({0.5F, 0.5F, 4.0F}).value();
        shaft  = world.system<ecs::model_system>().publish_static(std::move(draft)).value();
        height = floor_at(0.0F, 0.0F) + 24.0F;
    }

    [[nodiscard]] auto cell(
        float32 units
    ) const -> int32 {
        const auto& grid = *world.system<ecs::world_grid_system>().grid();
        return static_cast<int32>(
            std::floor(units / static_cast<float32>(grid.world_units_per_voxel()))
        );
    }

    auto wall(
        float32 face_z, voxel stuff = color_ids::gray[9]
    ) -> void {
        auto& grid = *world.system<ecs::world_grid_system>().grid();
        static_cast<void>(grid.fill_voxels(
            {cell(-32.0F), cell(height - 32.0F), cell(face_z)},
            {cell(31.0F), cell(height + 31.0F), cell(face_z) + 1},
            stuff
        ));
    }

    [[nodiscard]] auto part(
        const vec3f& at, const vec3i& size
    ) -> ecs::entity {
        auto model = vw::content::model_draft::create(size);
        REQUIRE(model->fill(color_ids::gray[9]));
        REQUIRE(model->set_pivot({
            static_cast<float32>(size.x) * 0.5F,
            static_cast<float32>(size.y) * 0.5F,
            static_cast<float32>(size.z) * 0.5F,
        }));
        const auto ent =
            world.create()
                .with<ecs::hierarchy_component>()
                .with<ecs::transform_component>()
                .with<ecs::spatial_component>()
                .with<ecs::model_component>()
                .get_entity();
        world.system<ecs::model_system>().replace_content(ent, std::move(*model)).value();
        world.edit<ecs::spatial_component>(ent).layer = ecs::spatial_layer::character;
        world.edit<ecs::transform_component>(ent).set_position(at);
        world.modify(ent).with(game::hurtbox_component{ent, game::body_zone::torso});
        return ent;
    }

    auto loose(
        float32 keep_in_ground, float32 keep_in_body, const vec3f& velocity = {0.0F, 0.0F, 500.0F}
    ) -> ecs::entity {
        return loose_from({0.0F, height, 0.0F}, velocity, keep_in_ground, keep_in_body);
    }

    auto loose_from(
        const vec3f& from, const vec3f& velocity, float32 keep_in_ground, float32 keep_in_body
    ) -> ecs::entity {
        return world.system<game::projectile_system>().launch({
            .model          = shaft,
            .position       = from,
            .velocity       = velocity,
            .leaves         = world.resource<game::item_catalog>().arrow_kind(),
            .keep_in_ground = keep_in_ground,
            .keep_in_body   = keep_in_body,
        });
    }
};

}  // namespace

TEST_CASE(
    "an arrow kept in the wall stays where it struck and is picked up as one arrow", "[game][drops]"
) {
    butts place;
    place.wall(152.0F);
    place.tick();

    const auto arrow = place.loose(1.0F, 0.0F);
    place.run_for(0.6F);
    REQUIRE(place.world.registry().alive(arrow));
    REQUIRE(place.world.has<game::dropped_component>(arrow));
    CHECK_FALSE(place.world.has<game::projectile_component>(arrow));
    CHECK_FALSE(place.world.has<ecs::rigid_body_component>(arrow));
    CHECK(place.world.get<game::dropped_component>(arrow).thing.kind == place.thing("arrows").kind);
    const vec3f stuck_at = place.world.get<ecs::transform_component>(arrow).get_position();
    CHECK(stuck_at.z == Catch::Approx(152.0F).margin(0.5F));

    place.run_for(0.5F);
    REQUIRE(place.world.registry().alive(arrow));
    CHECK(place.world.get<ecs::transform_component>(arrow).get_position() == stuck_at);

    const auto taker = place.taker({0.0F, place.floor_at(0.0F, 120.0F), 120.0F});
    CHECK(place.ground().pick_up(taker, arrow) == 1);
    CHECK(place.count_of(taker, "arrows") == 1);
    CHECK_FALSE(place.world.registry().alive(arrow));
}

TEST_CASE(
    "an arrow kept in the wall is a fixed body along its shaft, turned as the arrow flew",
    "[game][drops]"
) {
    butts place;
    place.wall(152.0F);
    place.tick();

    const vec3f flight{0.0F, -150.0F, 500.0F};
    const auto arrow = place.loose_from({0.0F, place.height + 30.0F, 0.0F}, flight, 1.0F, 0.0F);
    place.run_for(0.6F);
    REQUIRE(place.world.has<game::dropped_component>(arrow));
    CHECK(place.world.get<ecs::spatial_component>(arrow).layer == ecs::spatial_layer::prop);

    const auto& physics = place.world.system<ecs::physics_system>();
    const auto body     = physics.body_of(arrow);
    REQUIRE(physics.space().contains(body));
    CHECK(physics.space().motion_of(body) == physics::body_motion::fixed);
    CHECK(physics.space().layer_of(body) == ecs::spatial_layer::prop);
    const physics::oriented_box& shaft = physics.space().box_of(body);
    CHECK(math::dot(shaft.axes[2], math::normalize(flight)) == Catch::Approx(1.0F).margin(0.001F));
    CHECK(shaft.half.z == Catch::Approx(4.0F));
    CHECK(shaft.half.x == Catch::Approx(0.5F));

    const vec3f down_from = shaft.center + vec3f{0.0F, 20.0F, 0.0F};
    const auto met =
        physics.space().cast_ray(nullptr, down_from, shaft.center, physics::every_layer);
    REQUIRE(met.has_value());
    CHECK(met->body == body);
}

TEST_CASE(
    "an arrow kept in the wall falls out as a lying arrow when its voxel is dug away",
    "[game][drops]"
) {
    butts place;
    place.wall(152.0F);
    place.tick();

    const auto arrow = place.loose(1.0F, 0.0F);
    place.run_for(0.6F);
    REQUIRE(place.world.has<game::dropped_component>(arrow));
    CHECK(place.lying().size() == 1);

    place.wall(176.0F);
    place.run_for(0.1F);
    REQUIRE(place.world.registry().alive(arrow));

    place.wall(152.0F, color_ids::air);
    place.run_for(0.1F);
    CHECK_FALSE(place.world.registry().alive(arrow));
    ecs::entity fallen;
    place.world.for_each<game::dropped_component>(
        [&](ecs::entity ent, const game::dropped_component&) { fallen = ent; }
    );
    REQUIRE(fallen.is_valid());
    CHECK(place.world.has<ecs::rigid_body_component>(fallen));
    CHECK(place.lying().size() == 1);
    CHECK(place.lying().front().kind == place.thing("arrows").kind);

    place.run_for(2.0F);
    CHECK(place.place_of(fallen).y < place.height - 10.0F);
}

TEST_CASE(
    "an arrow not kept leaves nothing behind", "[game][drops]"
) {
    butts place;
    place.wall(152.0F);
    place.tick();

    const auto arrow = place.loose(0.0F, 0.0F);
    place.run_for(0.6F);
    CHECK_FALSE(place.world.registry().alive(arrow));
    CHECK(place.lying().empty());
}

TEST_CASE(
    "an arrow kept in a body falls out as a lying arrow when the body is gone", "[game][drops]"
) {
    butts place;
    const auto body = place.part({0.0F, place.height, 150.0F}, {16, 32, 16});
    place.tick();

    const auto arrow = place.loose(0.0F, 1.0F);
    place.run_for(0.6F);
    REQUIRE(place.world.get<game::projectile_component>(arrow).stuck);
    REQUIRE(place.world.get<game::projectile_component>(arrow).kept);
    CHECK(place.lying().empty());

    place.world.destroy(body);
    place.run_for(0.1F);
    CHECK_FALSE(place.world.registry().alive(arrow));
    const auto fallen = place.lying();
    REQUIRE(fallen.size() == 1);
    CHECK(fallen.front().count == 1);
    CHECK(place.world.resource<game::item_catalog>().kind(fallen.front().kind).id == "arrows");
}

TEST_CASE(
    "an arrow sticks in a chest and in a lying thing by their bodies", "[game][drops]"
) {
    butts place;
    const auto chest   = place.settled_chest({0.0F, 200.0F, 150.0F});
    const vec3f ground = place.place_of(chest);
    const auto into_chest =
        place.loose_from({0.0F, ground.y + 6.0F, 0.0F}, {0.0F, 0.0F, 500.0F}, 0.0F, 1.0F);
    place.run_for(0.6F);
    REQUIRE(place.world.get<game::projectile_component>(into_chest).stuck);
    CHECK(place.world.get<game::projectile_component>(into_chest).stuck_in == chest);
    CHECK(place.place_of(into_chest).z == Catch::Approx(ground.z - 5.5F).margin(0.5F));

    const auto thing = place.ground().drop(
        {-100.0F, ground.y + 20.0F, 150.0F}, place.thing("helmet_heavy_templar_1")
    );
    place.run_for(2.0F);
    REQUIRE(place.contact_of(thing).grounded);
    const float32 tall = place.world.get<ecs::collider_component>(thing).body()->size.y;
    const vec3f lies   = place.place_of(thing);
    const auto into_thing =
        place.loose_from({-100.0F, lies.y + (tall * 0.5F), 0.0F}, {0.0F, 0.0F, 500.0F}, 0.0F, 1.0F);
    place.run_for(0.6F);
    REQUIRE(place.world.get<game::projectile_component>(into_thing).stuck);
    CHECK(place.world.get<game::projectile_component>(into_thing).stuck_in == thing);
}

// см. docs/architecture/world.md#мировая-сетка
TEST_CASE(
    "the altar is set down as furniture and stops a walker", "[game][drops]"
) {
    field place;
    const auto altar =
        place.world.create()
            .with<ecs::hierarchy_component>()
            .with<ecs::transform_component>()
            .with<ecs::spatial_component>()
            .get_entity();
    ecs::apply_node(
        place.world, altar, place.assets.get_entity("p_altar", "root"), place.assets.library()
    );
    place.world.edit<ecs::transform_component>(altar).set_position({40.0F, 200.0F, 24.0F});
    place.world.system<game::surface_placement_system>().place_fixture(altar, {40.0F, 24.0F}, 1.0F);
    place.run_for(0.5F);
    REQUIRE(place.world.has<ecs::fixture_component>(altar));
    REQUIRE(place.world.get<ecs::fixture_component>(altar).is_seated());
    CHECK(place.world.get<ecs::spatial_component>(altar).layer == ecs::spatial_layer::fixture);
    const vec3f ground = place.place_of(altar);
    CHECK(ground.y == Catch::Approx(place.floor_at(40.0F, 24.0F)));

    const auto walker = place.walker(ground - vec3f{30.0F, 0.0F, 0.0F});
    auto& physics     = place.world.system<ecs::physics_system>();
    for (float32 elapsed = 0.0F; elapsed < 1.5F; elapsed += tick_seconds) {
        place.world.edit<ecs::rigid_body_component>(walker).velocity = {
            60.0F, place.body_of(walker).velocity.y, 0.0F
        };
        place.tick();
    }
    CHECK(place.place_of(walker).x == Catch::Approx(ground.x - 13.5F).margin(0.5F));
}

// см. docs/architecture/world.md#мировая-сетка
TEST_CASE(
    "a thing set down as furniture without a solid box stands where it landed and seats nothing",
    "[game][drops]"
) {
    field place;
    const auto bare =
        place.world.create()
            .with<ecs::hierarchy_component>()
            .with<ecs::transform_component>()
            .with<ecs::spatial_component>()
            .get_entity();
    place.world.edit<ecs::transform_component>(bare).set_position({40.0F, 200.0F, 24.0F});
    place.world.system<game::surface_placement_system>().place_fixture(bare, {40.0F, 24.0F}, 1.0F);
    place.run_for(0.2F);
    CHECK_FALSE(place.world.system<game::surface_placement_system>().is_waiting(bare));
    CHECK_FALSE(place.world.has<ecs::fixture_component>(bare));
    CHECK(place.place_of(bare).y == Catch::Approx(place.floor_at(40.0F, 24.0F)));
}

TEST_CASE(
    "the weight of the armour worn picks a roll or a dash", "[game][drops][dodge]"
) {
    const auto dashes_in = [](std::initializer_list<std::string_view> armour) {
        field place;
        const auto hero = place.taker({0.0F, place.floor_at(0.0F, 0.0F) + 2.0F, 0.0F});
        place.world.system<game::dodge_system>().grant(hero);
        auto& outfit = place.world.system<game::outfit_system>();
        for (const std::string_view id : armour) {
            REQUIRE(outfit.give(hero, place.thing(id)));
            REQUIRE(outfit.wear(hero, bag_index_of(place, hero, id)).has_value());
        }
        place.run_for(0.5F);

        auto& control     = place.world.system<client::local_control_system>();
        const auto dodge  = client::action_bit(game::command_action::dodge);
        const uint64 next = place.world.tick_count() + 1;
        for (uint64 tick = next; tick < next + 3; ++tick) {
            client::input_frame frame;
            frame.tick    = tick;
            frame.held    = dodge;
            frame.pressed = tick == next ? dodge : 0;
            control.submit(hero, frame);
        }
        const game::fighter_view state{place.world, hero};
        for (int32 tick = 0; tick < 30 && !state.dodge().is_dodging(); ++tick) {
            place.tick();
        }
        REQUIRE(state.dodge().is_dodging());
        return state.dodge().is_dashing();
    };
    CHECK_FALSE(dashes_in({}));
    CHECK_FALSE(dashes_in({"chestplate_medium_hood_1", "helmet_heavy_templar_1"}));
    CHECK(dashes_in({"chestplate_heavy_templar_1"}));
    CHECK(dashes_in({"chestplate_medium_hood_1", "helmet_heavy_templar_1", "boots_heavy_1"}));
}

TEST_CASE(
    "an archer walking by lying arrows takes them without a key, a warrior does not",
    "[game][drops][arrows]"
) {
    field place;
    const float32 ground = place.floor_at(0.0F, 0.0F);
    auto& drops          = place.ground();
    const auto near_by   = drops.drop({24.0F, ground + 20.0F, 0.0F}, place.thing("arrows", 3));
    const auto far_off   = drops.drop({60.0F, ground + 20.0F, 0.0F}, place.thing("arrows", 2));
    place.run_for(1.0F);
    REQUIRE(place.world.has<game::dropped_component>(near_by));

    auto& fighters     = place.world.system<game::fighter_system>();
    const auto warrior = place.taker({0.0F, ground, 0.0F});
    fighters.become(warrior, class_named("warrior"));
    const uint32 before = place.count_of(warrior, "arrows");
    place.tick();
    CHECK(place.count_of(warrior, "arrows") == before);
    REQUIRE(place.world.has<game::dropped_component>(near_by));
    place.world.edit<ecs::transform_component>(warrior).set_position({200.0F, ground, 200.0F});

    const auto hero = place.taker({0.0F, ground, 0.0F});
    fighters.become(hero, class_named("archer"));
    const uint32 carried = place.count_of(hero, "arrows");
    place.tick();
    CHECK(place.count_of(hero, "arrows") == carried + 3);
    CHECK_FALSE(place.world.registry().alive(near_by));
    CHECK(place.world.has<game::dropped_component>(far_off));
}

TEST_CASE(
    "an archer running at a lying arrow takes it before the body pushes it", "[game][drops][arrows]"
) {
    field place;
    const float32 ground = place.floor_at(0.0F, 0.0F);
    const float32 aside  = GENERATE(0.0F, 6.0F, 10.0F, 13.0F, 16.0F, 19.0F, 26.0F);
    const float32 ahead  = GENERATE(-40.0F, -43.0F, -47.0F);
    INFO("aside " << aside << " ahead " << ahead);
    const auto arrow = place.ground().drop({aside, ground + 4.0F, ahead}, place.thing("arrows"));
    REQUIRE(
        testing::wait_until(
            [&] { return place.world.get<ecs::loose_body_state_component>(arrow).asleep; },
            [&] { place.tick(); },
            90
        )
    );
    const vec3f lay = place.world.get<ecs::transform_component>(arrow).get_position();

    const auto hero = place.taker({0.0F, ground, 0.0F});
    place.world.system<game::fighter_system>().become(hero, class_named("archer"));
    const uint32 carried = place.count_of(hero, "arrows");
    place.world.system<client::local_control_system>().mapper().key(keyboard::keys::W, true);
    float32 pushed = 0.0F;
    for (int32 tick = 0; tick < 120 && place.world.registry().alive(arrow); ++tick) {
        const vec3f at = place.world.get<ecs::transform_component>(arrow).get_position();
        pushed         = std::max(pushed, math::length(vec3f{at.x - lay.x, 0.0F, at.z - lay.z}));
        place.tick();
    }
    place.world.system<client::local_control_system>().mapper().key(keyboard::keys::W, false);
    CHECK(place.count_of(hero, "arrows") == carried + 1);
    CHECK(pushed < 1.0F);
}

TEST_CASE(
    "arrows thrown out of the bag lie a moment before walking by takes them back",
    "[game][drops][arrows]"
) {
    field place;
    const float32 ground = place.floor_at(0.0F, 0.0F);
    const auto hero      = place.taker({0.0F, ground, 0.0F});
    place.world.system<game::fighter_system>().become(hero, class_named("archer"));
    place.tick();
    const uint32 carried = place.count_of(hero, "arrows");

    auto& drops       = place.ground();
    const auto thrown = drops.toss(hero, place.thing("arrows", 4));
    REQUIRE(place.world.get<game::dropped_component>(thrown).is_tossed());
    const float32 keep = drops.tuning().toss_keep_seconds;
    place.run_for(keep * 0.5F);
    const vec3f lying = place.world.get<ecs::transform_component>(thrown).get_position();
    place.world.edit<ecs::transform_component>(hero).set_position({lying.x, ground, lying.z});
    place.run_for(keep * 0.3F);
    CHECK(place.count_of(hero, "arrows") == carried);
    REQUIRE(place.world.has<game::dropped_component>(thrown));

    place.run_for(keep * 0.4F);
    CHECK(place.count_of(hero, "arrows") == carried + 4);
    CHECK_FALSE(place.world.registry().alive(thrown));
}

TEST_CASE(
    "an archer with a brain and an archer with a full bag leave lying arrows where they are",
    "[game][drops][arrows]"
) {
    field place;
    const float32 ground = place.floor_at(0.0F, 0.0F);
    const auto arrows    = place.ground().drop({4.0F, ground + 20.0F, 0.0F}, place.thing("arrows"));
    place.run_for(1.0F);

    auto& fighters  = place.world.system<game::fighter_system>();
    const auto ally = place.taker({0.0F, ground, 0.0F});
    fighters.become(ally, class_named("archer"));
    const uint32 before = place.count_of(ally, "arrows");
    place.world.system<game::brain_system>().grant(ally);
    place.tick();
    CHECK(place.count_of(ally, "arrows") == before);
    REQUIRE(place.world.has<game::dropped_component>(arrows));
    place.world.edit<ecs::transform_component>(ally).set_position({200.0F, ground, 200.0F});

    const auto full = place.taker({300.0F, ground, 300.0F});
    fighters.become(full, class_named("archer"));
    auto& outfit = place.world.system<game::outfit_system>();
    while (place.world.get<game::inventory_component>(full).free_slots() > 0) {
        REQUIRE(outfit.give(full, place.thing("boots_heavy_1")) == 1);
    }
    const uint32 carried = place.count_of(full, "arrows");
    place.world.edit<ecs::transform_component>(full).set_position({0.0F, ground, 0.0F});
    place.tick();
    CHECK(place.count_of(full, "arrows") == carried);
    CHECK(place.world.has<game::dropped_component>(arrows));
}
