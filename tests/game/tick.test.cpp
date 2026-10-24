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
            trace_.push_back(placed.get_world_matrix() * vec3f{});
            trace_.push_back(placed.get_world_matrix() * vec3f{0.0F, 0.0F, 10.0F});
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

struct duelist {
    ecs::world world;
    asset::vox_parser_plain parser;
    asset::model_library library{
        world.resource<asset::model_registry>(), world.voxel_types(), VW_ASSET_DIR
    };
    asset::asset_storage assets{parser, library};
    ecs::entity player;

    duelist() {
        assets.load_prefab("p_humanoid", asset::asset_ref{"prefabs/p_humanoid.vox"});
        assets.load_prefab("p_sword", asset::asset_ref{"prefabs/p_sword.vox"});
        assets.load_prefab("p_shield", asset::asset_ref{"prefabs/p_shield.vox"});
        game::install_systems(world, assets);

        player = world.system<game::fighter_system>().spawn();
        world.system<game::control_system>().control_locally(player);
        world.system<game::fighter_system>().arm(player, game::loadout::melee);
    }
};

constexpr uint64 traced_ticks = 90;

auto trace_at(
    float32 frame_seconds
) -> std::vector<vec3f> {
    duelist d;
    auto& trace = d.world.add_system<tick_trace_system>(ecs::tick_stage::after_engine);
    const game::fighter_view fighter{d.world, d.player};
    trace.watch(d.player);
    trace.watch(fighter.body().get_pose());
    trace.watch(fighter.hands().get_item_entity(game::hand_side::right));

    auto& mapper = d.world.system<game::control_system>().mapper();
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

}  // namespace

// см. docs/ENGINE.md#тик-и-кадр
TEST_CASE(
    "the tick does not depend on the frame length", "[game][tick]"
) {
    const auto slow = trace_at(1.0F / 30.0F);
    const auto fast = trace_at(1.0F / 144.0F);

    REQUIRE(slow == fast);

    const auto blade_at = [&](uint64 tick) { return slow[(tick * 3 * 2) + 4]; };
    REQUIRE(blade_at(0) != blade_at(traced_ticks / 2));
}
