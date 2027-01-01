module vw.testbed;

import std;
import vw.core;
import vw.world;
import vw.gfx.window;
import vw.gfx;
import vw.testbed.creative;

namespace vw::testbed {

auto testbed_app::update_hovered_() -> void {
    hovered_.reset();
    if (!camera_controller_->is_mouse_captured() || !selection_.selected() || !world_ready_ ||
        world_waiting()) {
        return;
    }
    hovered_ = pick_voxel(grid(), camera().get_position(), camera().get_forward(), reach_voxels_);
}

auto testbed_app::mark_lights_() -> void {
    if (!shows_lights_) {
        return;
    }

    const auto scale    = static_cast<float32>(generator_params_.world_units_per_voxel);
    const float32 cube  = 0.3F * scale;
    const float32 reach = 0.6F * scale;
    auto& world         = get_engine().get_world();
    auto& renderer      = get_engine().get_renderer();
    for (auto [ent, light, transform] :
         world.registry().view<ecs::light_component, ecs::transform_component>()) {
        const vec3f at = ecs::shown_position_of(world, ent);
        renderer.draw_box(at - vec3f{cube * 0.5F}, vec3f{cube}, colors::amber_8);
        for (const vec3f along :
             {vec3f{reach, 0.0F, 0.0F}, vec3f{0.0F, reach, 0.0F}, vec3f{0.0F, 0.0F, reach}}) {
            renderer.draw_line(at - along, at + along, colors::amber_8);
        }
    }
}

auto testbed_app::handle_mouse_press_(
    plat::mouse::buttons button
) -> void {
    using enum plat::mouse::buttons;
    switch (button) {
        case LEFT:
            handle_edit_(edit_action::remove);
            break;
        case RIGHT:
            handle_edit_(edit_action::place);
            break;
        case MIDDLE:
            handle_edit_(edit_action::sample);
            break;
        default:
            break;
    }
}

auto testbed_app::handle_edit_(
    edit_action action
) -> void {
    update_hovered_();
    if (!hovered_) {
        return;
    }

    edit_refused_seconds_ = 0.0F;
    const auto hit        = *hovered_;
    switch (action) {
        case edit_action::sample:
            selection_.sample(grid().matter_at(hit.solid_voxel_pos));
            return;
        case edit_action::torch:
            place_torch_(hit.empty_voxel_pos);
            return;
        case edit_action::state: {
            auto edit = grid().begin_edit();
            if (edit &&
                edit->set_state(
                    hit.solid_voxel_pos, voxel_state{static_cast<uint8>(state_bits_)}
                ) &&
                edit->commit()) {
                return;
            }
            break;
        }
        case edit_action::place:
        case edit_action::remove:
            if (apply_brush(
                    grid(), hit, action, selection_, grid().cell_of(camera().get_position())
                )) {
                return;
            }
            break;
    }
    edit_refused_seconds_ = 1.5F;
}

auto testbed_app::dig_pit_() -> void {
    const int32 scale = generator_params_.world_units_per_voxel;
    const auto pos    = get_engine().get_camera().get_position();
    const int32 vx    = static_cast<int32>(std::floor(pos.x / static_cast<float32>(scale)));
    const int32 vz    = static_cast<int32>(std::floor(pos.z / static_cast<float32>(scale)));
    const auto top    = world_grid_->get_surface_voxel_y(vx, vz);
    if (!top) {
        storage_action_ = std::format("no ground under voxel {},{}", vx, vz);
        return;
    }
    constexpr int32 half  = 6;
    constexpr int32 depth = 12;
    auto edit             = world_grid_->begin_edit();
    if (!edit) {
        storage_action_ = "the grid refused an edit";
        return;
    }
    const auto cut = edit->fill_voxels(
        {vx - half, *top - depth, vz - half}, {vx + half, *top, vz + half}, voxel{}
    );
    const bool done = cut.has_value() && edit->commit().has_value();
    storage_action_ =
        done ? std::format("pit at {},{},{}", vx, *top, vz) : std::string{"the pit was refused"};
}

auto testbed_app::drop_layer_() -> void {
    const vec3i at = grid().cell_of(camera().get_position()) + vec3i{0, 48, 0};
    constexpr vec3i radius{3, 0, 3};
    auto edit = grid().begin_edit();
    if (!edit || edit->fill_voxels(at - radius, at + radius, falling_voxel, true) != 49U ||
        !edit->commit()) {
        storage_action_ = "could not place a full 7x7 layer";
        return;
    }
    selection_.sample(falling_voxel);
    storage_action_ = std::format("falling from {},{},{}", at.x, at.y, at.z);
}

auto testbed_app::place_bridge_() -> void {
    const auto forward  = camera().get_forward();
    const float32 reach = 16.0F * static_cast<float32>(world_units_per_voxel());
    const auto at       = grid().cell_of(camera().get_position() + forward * reach);
    if (!place_sleeping_bridge(world(), at, std::abs(forward.z) >= std::abs(forward.x))) {
        storage_action_ = "bridge needs open air 16 voxels ahead";
        return;
    }
    selection_.sample(falling_voxel);
    storage_action_ = std::format("sleeping bridge at {},{},{}", at.x, at.y, at.z);
}

auto testbed_app::place_formation_(
    falling_shape shape
) -> void {
    const auto forward = camera().get_forward();
    const vec3f heading{forward.x, 0.0F, forward.z};
    if (math::length(heading) < 0.01F) {
        storage_action_ = "look towards the horizon to place a shape";
        return;
    }
    const float32 reach = 40.0F * static_cast<float32>(world_units_per_voxel());
    const auto eye      = camera().get_position();
    const auto at       = grid().cell_of(eye + math::normalize(heading) * reach) - vec3i{0, 2, 0};
    const auto form     = make_falling_formation(shape, std::abs(forward.z) >= std::abs(forward.x));
    auto edit           = grid().begin_edit();
    const auto name     = shape == falling_shape::mountain ? "mountain" : "arch";
    if (!edit || !form.stage(*edit, at) || !commit_sleeping(world(), *edit)) {
        storage_action_ = std::format("{} needs open air 40 voxels ahead", name);
        return;
    }
    selection_.sample(falling_voxel);
    storage_action_ =
        std::format("aim at the base of the sleeping {} at {},{},{}", name, at.x, at.y, at.z);
}

auto testbed_app::wake_nearby_() -> void {
    const auto hit =
        pick_voxel(grid(), camera().get_position(), camera().get_forward(), reach_voxels_);
    if (!hit) {
        storage_action_ = "aim at a block within reach to wake nearby cells";
        return;
    }
    const auto at = hit->solid_voxel_pos;
    constexpr vec3i radius{2};
    grid().wake_cells(at - radius, at + radius);
    storage_action_ = std::format("wake near {},{},{}", at.x, at.y, at.z);
}

}  // namespace vw::testbed
