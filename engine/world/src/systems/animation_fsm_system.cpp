module vw.world;

import std;
import vw.core;
import vw.world.content;

namespace vw::ecs {

animation_fsm_system::animation_fsm_system(
    world& w
)
    : world_(&w) {}

auto animation_fsm_system::update(
    float32
) -> void {
    auto view = world_->registry().view<animation_fsm_component, animation_player_component>();

    auto& anims = world_->system<animation_system>();
    for (auto [ent, fsm_comp, player_comp] : view) {
        fill_builtins_(ent, fsm_comp.board);
        for (const auto& [name, value] : fsm_comp.pinned) {
            fsm_comp.board.set(name, value);
        }

        auto& triggers = fsm_comp.triggers;
        for (std::size_t i = 0; i < fsm_comp.machine_count(); ++i) {
            if (!player_comp.has_layer(i)) {
                player_comp.add_layer(i);
                anims.rebuild_target_map(ent);
            }

            auto& machine     = fsm_comp.machines[i];
            auto& lm          = player_comp.layer(i);
            const auto& layer = lm;

            if (layer.state == ::vw::content::animation_state::stopped && !layer.clip) {
                const auto* state = machine.get_current_state_node();
                if (!state) {
                    continue;
                }

                if (state->clip) {
                    anims.blend_to(ent, i, state->clip);
                    lm.loop_mode      = state->loop_mode;
                    lm.playback_speed = state->playback_speed;
                    lm.fade_out       = state->layer_blend_out;

                    lm.play(state->layer_blend_in);
                    continue;
                }
            }

            auto result = machine.evaluate(layer, triggers, fsm_comp.board);
            if (!result) {
                continue;
            }

            if (result->clip) {
                const bool shown =
                    layer.state == ::vw::content::animation_state::playing && !layer.fade_is_out;
                const float32 lingering = layer.fade_is_out ? layer.fade_influence : 0.0f;
                anims.blend_to(ent, i, result->clip, result->blend);
                lm.loop_mode      = result->loop_mode;
                lm.playback_speed = result->playback_speed;
                lm.fade_out       = result->layer_blend_out;

                if (!shown) {
                    lm.play(result->layer_blend_in, lingering);
                }
            } else if (layer.state == ::vw::content::animation_state::playing &&
                       !layer.fade_is_out) {
                lm.stop(result->blend);
            }

            machine.apply_transition(*result);
        }
        triggers.clear();
        if (fsm_comp.machine_count() > 0) {
            world_->registry().request_change<animation_player_component>(ent);
        }
    }
}

auto animation_fsm_component::add_machine(
    std::size_t index, ::vw::content::animation_fsm machine
) -> void {
    if (index >= machines.size()) {
        machines.resize(index + 1);
    }
    machines[index] = std::move(machine);
}

auto animation_fsm_system::fill_builtins_(
    entity ent, ::vw::content::fsm_blackboard& board
) const -> void {
    auto& registry = world_->registry();

    if (registry.has<movement_intent_component>(ent)) {
        const auto& wish = registry.get<movement_intent_component>(ent).wish_velocity;
        const vec3f planar{wish.x, 0.0F, wish.z};
        const float32 speed = math::length(planar);
        board.set("speed", speed);

        vec3f along_body{0.0F, 0.0F, 0.0F};
        if (speed > math::epsilon && registry.has<transform_component>(ent)) {
            const mat4f turn =
                math::rotation_matrix(registry.get<transform_component>(ent).get_rotation());
            const vec3f moved = planar / speed;
            along_body        = {
                math::dot(moved, turn * vec3f{1.0F, 0.0F, 0.0F}),
                0.0F,
                math::dot(moved, turn * vec3f{0.0F, 0.0F, 1.0F}),
            };
        }
        board.set("dir_x", along_body.x);
        board.set("dir_z", along_body.z);
    }

    if (registry.has<rigid_body_component>(ent)) {
        board.set("grounded", registry.get<rigid_body_state_component>(ent).grounded ? 1.0F : 0.0F);
    }
}

auto animation_fsm_component::fire_trigger(
    std::string_view name
) -> void {
    triggers.emplace(name);
}

auto animation_fsm_component::set_parameter(
    std::string_view name, float32 value
) -> void {
    board.set(name, value);
}

auto animation_fsm_component::declare_parameters(
    const ::vw::content::voxf_data& data
) -> void {
    ::vw::content::apply_defaults(data, board);
    for (const auto& param : data.params) {
        if (!std::ranges::contains(
                declared, param.name, &::vw::content::animation_parameter::name
            )) {
            declared.push_back(param);
        }
    }
}

auto animation_fsm_component::pin_parameter(
    std::string_view name, float32 value
) -> void {
    board.set(name, value);
    const auto slot = std::ranges::find(pinned, name, &pinned_parameter::first);
    if (slot != pinned.end()) {
        slot->second = value;
        return;
    }
    pinned.emplace_back(std::string{name}, value);
}

auto animation_fsm_component::unpin_parameter(
    std::string_view name
) -> void {
    std::erase_if(pinned, [name](const pinned_parameter& one) { return one.first == name; });
}

auto animation_fsm_component::unpin_all_parameters() -> void {
    pinned.clear();
}

auto animation_machines_component::remove(
    std::size_t index
) -> void {
    if (index < sources.size()) {
        sources.erase(sources.begin() + static_cast<std::ptrdiff_t>(index));
    }
}

auto animation_machines_component::move(
    std::size_t from, std::size_t to
) -> void {
    if (from >= sources.size() || to >= sources.size() || from == to) {
        return;
    }
    auto ref = std::move(sources[from]);
    sources.erase(sources.begin() + static_cast<std::ptrdiff_t>(from));
    sources.insert(sources.begin() + static_cast<std::ptrdiff_t>(to), std::move(ref));
}

}  // namespace vw::ecs
