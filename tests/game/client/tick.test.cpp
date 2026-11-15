#include <catch2/catch_test_macros.hpp>

import std;

import vw.core;
import vw.gfx.window;
import vw.world.content;
import vw.world;
import vw.game;
import vw.game.client;
import vw.gfx;

using namespace vw;
using keyboard::keys;

namespace {

class tick_trace_system final {
public:
    static constexpr std::string_view system_name = "tick_trace";

    explicit tick_trace_system(
        ecs::world& w
    )
        : world_{&w} {}

    auto watch(
        ecs::entity ent
    ) -> void {
        watched_.push_back(ent);
    }

    auto update(
        float32
    ) -> void {
        for (const ecs::entity ent : watched_) {
            const auto& placed = world_->get<ecs::transform_component>(ent);
            trace_.push_back(ecs::world_matrix_of(*world_, ent) * vec3f{});
            trace_.push_back(ecs::world_matrix_of(*world_, ent) * vec3f{0.0F, 0.0F, 10.0F});
        }
    }

    [[nodiscard]] auto trace() const -> const std::vector<vec3f>& {
        return trace_;
    }

private:
    ecs::world* world_;
    std::vector<ecs::entity> watched_;
    std::vector<vec3f> trace_;
};

struct held_tick {
    uint32 hold    = 0;
    uint32 charges = 0;
    uint32 heavy   = 0;

    [[nodiscard]] auto operator==(const held_tick&) const -> bool = default;
};

class hold_trace_system final {
public:
    static constexpr std::string_view system_name = "hold_trace";

    explicit hold_trace_system(
        ecs::world& w
    )
        : world_{&w} {}

    auto watch(
        ecs::entity ent
    ) -> void {
        fighter_ = ent;
    }

    auto update(
        float32
    ) -> void {
        const game::fighter_view fighter{*world_, fighter_};
        const auto& input = world_->get<game::control_component>(fighter_);
        trace_.push_back({
            .hold    = input.hold_ticks(game::command_action::attack),
            .charges = fighter.sword().charge_count,
            .heavy   = fighter.sword().heavy_strike_count,
        });
    }

    [[nodiscard]] auto trace() const -> const std::vector<held_tick>& {
        return trace_;
    }

private:
    ecs::world* world_;
    ecs::entity fighter_ = ecs::invalid_entity;
    std::vector<held_tick> trace_;
};

struct duelist {
    ecs::world world;
    vw::content::vox_parser_plain parser;
    vw::content::model_library library{
        world.resource<vw::content::model_registry>(), world.voxel_types(), VW_ASSET_DIR
    };
    vw::content::asset_storage assets{parser, library};
    ecs::entity player;

    duelist() {
        assets.load_prefab("p_humanoid", vw::content::asset_ref{"prefabs/p_humanoid.vox"});
        assets.load_prefab("p_sword", vw::content::asset_ref{"prefabs/p_sword.vox"});
        assets.load_prefab("p_shield", vw::content::asset_ref{"prefabs/p_shield.vox"});
        gfx::install_presentation(world);
        client::install_systems(world, assets);

        player = world.system<game::fighter_system>().spawn();
        world.system<client::local_control_system>().control_locally(player);
        world.system<game::fighter_system>().arm(player, game::loadout::melee);
    }
};

constexpr uint64 traced_ticks = 90;

auto trace_at(
    float32 frame_seconds
) -> std::vector<vec3f> {
    duelist d;
    auto& trace = d.world.add_system<tick_trace_system>(ecs::tick_stage::react);
    const game::fighter_view fighter{d.world, d.player};
    trace.watch(d.player);
    trace.watch(fighter.rig().get_pose());
    trace.watch(fighter.hands().get_item_entity(game::hand_side::right));

    auto& mapper = d.world.system<client::local_control_system>().mapper();
    mapper.key(keys::W, true);
    mapper.button(mouse::buttons::LEFT, true);
    mapper.button(mouse::buttons::LEFT, false);
    while (d.world.tick_count() < traced_ticks) {
        d.world.update(frame_seconds);
        d.world.clear_changed();
    }

    auto kept = trace.trace();
    kept.resize(traced_ticks * 3 * 2);
    return kept;
}

constexpr uint64 charge_from   = 10;
constexpr uint64 charge_until  = 70;
constexpr uint64 charged_ticks = 100;

struct charged_run {
    std::vector<held_tick> holds;
    std::vector<vec3f> places;
};

auto charge_at(
    float32 frame_seconds
) -> charged_run {
    duelist d;
    auto& control = d.world.system<client::local_control_system>();
    control.control_locally(ecs::invalid_entity);
    auto& holds  = d.world.add_system<hold_trace_system>(ecs::tick_stage::react);
    auto& places = d.world.add_system<tick_trace_system>(ecs::tick_stage::react);
    const game::fighter_view fighter{d.world, d.player};
    holds.watch(d.player);
    places.watch(d.player);
    places.watch(fighter.hands().get_item_entity(game::hand_side::right));

    client::input_frame pressing;
    pressing.tick    = charge_from;
    pressing.held    = client::action_bit(game::command_action::attack);
    pressing.pressed = client::action_bit(game::command_action::attack);
    control.submit(d.player, pressing);

    client::input_frame letting_go;
    letting_go.tick     = charge_until;
    letting_go.released = client::action_bit(game::command_action::attack);
    control.submit(d.player, letting_go);

    while (d.world.tick_count() < charged_ticks) {
        d.world.update(frame_seconds);
        d.world.clear_changed();
    }

    charged_run run{.holds = holds.trace(), .places = places.trace()};
    run.holds.resize(charged_ticks);
    run.places.resize(charged_ticks * 2 * 2);
    return run;
}

}  // namespace

TEST_CASE(
    "the tick does not depend on the frame length", "[game][tick]"
) {
    const auto slow = trace_at(1.0F / 30.0F);
    const auto fast = trace_at(1.0F / 144.0F);

    REQUIRE(slow == fast);

    const auto blade_at = [&](uint64 tick) { return slow[(tick * 3 * 2) + 4]; };
    REQUIRE(blade_at(0) != blade_at(traced_ticks / 2));
}

TEST_CASE(
    "a charged attack held for the same ticks is the same at any frame length", "[game][tick]"
) {
    const auto slow = charge_at(1.0F / 30.0F);
    const auto fast = charge_at(1.0F / 144.0F);

    REQUIRE(slow.holds == fast.holds);
    REQUIRE(slow.places == fast.places);

    const auto at = [&](uint64 tick) { return slow.holds[tick - 1]; };
    REQUIRE(at(charge_until - 1).hold == charge_until - 1 - charge_from);
    REQUIRE(at(charge_until).hold == charge_until - 1 - charge_from);
    REQUIRE(at(charge_until + 1).hold == 0);
    REQUIRE(at(charged_ticks).charges == 1);
    REQUIRE(at(charged_ticks).heavy == 1);
}
