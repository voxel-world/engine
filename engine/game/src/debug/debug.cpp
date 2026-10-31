module vw.game;

import std;
import vw.core;
import vw.ecs;
import vw.world;
import vw.physics;

namespace vw::game {
namespace {

constexpr float32 path_mark = 3.0f;

auto add_hurtboxes(ecs::world& world, std::vector<debug_shape>& into) -> void {
    std::vector<physics::oriented_box> shown;
    world.for_each<hurtbox_component>([&](ecs::entity part, const hurtbox_component& box) {
        shown.clear();
        hurtbox_boxes(world, part, shown);
        const color tint = box.get_zone() == body_zone::head ? colors::amber_8
            : box.get_zone() == body_zone::shield            ? colors::blue_8
                                                             : colors::white;
        for (const auto& placed : shown) {
            into.push_back({shown_box(world, part, placed), tint});
        }
    });
}

auto add_strikes(ecs::world& world, std::vector<debug_shape>& into) -> void {
    const auto& strikes = world.system<strike_system>();
    world.for_each<strike_component>([&](ecs::entity weapon, const strike_component& blade) {
        if (const auto struck = strikes.box_of(weapon)) {
            into.push_back({shown_box(world, weapon, *struck), blade.open ? colors::red_8 : colors::purple_8});
        }
    });
}

auto add_arrows(ecs::world& world, std::vector<debug_shape>& into) -> void {
    world.for_each<projectile_component>([&](ecs::entity arrow, const projectile_component&) {
        if (const auto dealt = dealing_box(world, arrow)) {
            into.push_back({shown_box(world, arrow, *dealt), colors::purple_8});
        }
    });
}

auto add_paths(ecs::world& world, std::vector<debug_shape>& into) -> void {
    const float32 half = path_mark * 0.5f;
    world.for_each<brain_component>([&](ecs::entity, const brain_component& mind) {
        for (const vec3f& at : mind.get_path()) {
            into.push_back({{.center = at + vec3f{0.0f, half, 0.0f}, .half = {half, half, half}}, colors::green_8});
        }
    });
}

}  // namespace

// см. docs/architecture/game-controls.md#ввод-движение-и-камера
auto shown_box(
    const ecs::world& world, ecs::entity ent, const physics::oriented_box& box
) -> physics::oriented_box {
    const auto* placed = world.try_get<ecs::transform_component>(ent);
    if (placed == nullptr) {
        return box;
    }
    const auto ticked = math::inverse_matrix(ecs::world_matrix_of(world, ent));
    if (!ticked) {
        return box;
    }
    const mat4f moved = ecs::shown_matrix_of(world, ent) * *ticked;
    physics::oriented_box shown{.center = moved * box.center, .half = box.half};
    for (std::size_t axis = 0; axis < shown.axes.size(); ++axis) {
        shown.axes[axis] = math::normalize((moved * (box.center + box.axes[axis])) - shown.center);
    }
    return shown;
}

// см. docs/architecture/game-ai.md#ии-и-арена
auto collect_debug_shapes(
    ecs::world& world, std::vector<debug_shape>& into
) -> void {
    add_hurtboxes(world, into);
    add_strikes(world, into);
    add_arrows(world, into);
    add_paths(world, into);
}

}  // namespace vw::game
