module;

#include <imgui.h>

module vw.sculptor;

import std;

import vw.core;
import vw.ecs;
import vw.world;
import vw.platform;
import vw.gfx;

namespace vw::sculptor {
namespace {

constexpr std::size_t name_capacity = 64;

auto fresh_name(const std::vector<ecs::collider_box>& boxes) -> std::string {
    for (uint32 number = 1;; ++number) {
        std::string name = number == 1 ? std::string{"box"} : std::format("box_{}", number);
        if (!std::ranges::contains(boxes, name, &ecs::collider_box::name)) {
            return name;
        }
    }
}

auto drag_three(const char* label, vec3f& value, float32 speed) -> bool {
    bool changed = false;
    ImGui::PushID(label);
    ImGui::Text("%s", label);
    ImGui::SameLine(80.f);
    changed |= ImGui::DragFloat("##X", &value.x, speed, 0, 0, "%.3f");
    ImGui::SameLine();
    changed |= ImGui::DragFloat("##Y", &value.y, speed, 0, 0, "%.3f");
    ImGui::SameLine();
    changed |= ImGui::DragFloat("##Z", &value.z, speed, 0, 0, "%.3f");
    ImGui::PopID();
    return changed;
}

}  // namespace

collider_panel::collider_panel(
    engine_type& eng, app_state& st, operation_manager& op_manager
)
    : engine_(&eng), state_(&st), op_manager_(&op_manager) {}

// см. docs/ENGINE.md#коллайдер
auto collider_panel::render(
    float
) -> void {
    if (state_->scene.selected_name.empty()) {
        return;
    }

    auto& world    = engine_->get_world();
    const auto ent = state_->scene.name_to_entity[state_->scene.selected_name];
    if (!world.has<ecs::collider_component>(ent)) {
        return;
    }

    bool still_open = true;
    begin_panel(*state_, panel_slot::right, "Colliders", &still_open);
    if (!still_open) {
        state_->ui.show_colliders = false;
    }

    std::vector<ecs::collider_box> boxes = world.get<ecs::collider_component>(ent).get_boxes();
    bool changed                   = false;

    if (ImGui::Button("Add box")) {
        boxes.push_back({.name = fresh_name(boxes), .flags = ecs::collider_flags::takes_hits});
        changed = true;
    }
    ImGui::SameLine();
    ImGui::TextDisabled("blue takes, red deals, purple both");

    ImGui::Spacing();
    ImGui::Separator();
    ImGui::Spacing();

    if (boxes.empty()) {
        ImGui::TextDisabled("No boxes");
    }

    std::optional<std::size_t> removed;
    for (std::size_t index = 0; index < boxes.size(); ++index) {
        ecs::collider_box& box = boxes[index];
        ImGui::PushID(static_cast<int32>(index));

        constexpr ImGuiTreeNodeFlags flags =
            ImGuiTreeNodeFlags_OpenOnArrow | ImGuiTreeNodeFlags_OpenOnDoubleClick |
            ImGuiTreeNodeFlags_DefaultOpen;
        if (ImGui::TreeNodeEx("##box", flags, "%s", box.name.c_str())) {
            std::array<char, name_capacity> typed{};
            box.name.copy(typed.data(), typed.size() - 1);
            ImGui::PushItemWidth(160.0f);
            ImGui::Text("Name");
            ImGui::SameLine(80.f);
            if (ImGui::InputText(
                    "##name", typed.data(), typed.size(), ImGuiInputTextFlags_EnterReturnsTrue
                )) {
                const std::string wanted{typed.data()};
                const bool taken = std::ranges::contains(boxes, wanted, &ecs::collider_box::name);
                if (!wanted.empty() && !taken) {
                    box.name = wanted;
                    changed  = true;
                }
            }
            ImGui::PopItemWidth();

            vec3f turn         = math::quat_to_euler(box.rotation);
            vec3f turn_degrees = {
                math::degrees(turn.x), math::degrees(turn.y), math::degrees(turn.z)
            };

            ImGui::PushItemWidth(80.0f);
            changed |= drag_three("Pos", box.position, 0.1f);
            if (drag_three("Rot", turn_degrees, 0.5f)) {
                box.rotation = math::euler_to_quat(vec3f{
                    math::radians(turn_degrees.x), math::radians(turn_degrees.y),
                    math::radians(turn_degrees.z)
                });
                changed = true;
            }
            if (drag_three("Size", box.size, 0.1f)) {
                box.size = {
                    std::max(box.size.x, 0.1f), std::max(box.size.y, 0.1f),
                    std::max(box.size.z, 0.1f)
                };
                changed = true;
            }
            ImGui::PopItemWidth();

            bool solid  = ecs::has_flag(box.flags, ecs::collider_flags::solid);
            bool takes  = ecs::has_flag(box.flags, ecs::collider_flags::takes_hits);
            bool deals  = ecs::has_flag(box.flags, ecs::collider_flags::deals_hits);
            bool ticked = ImGui::Checkbox("solid", &solid);
            ImGui::SameLine();
            ticked |= ImGui::Checkbox("takes hits", &takes);
            ImGui::SameLine();
            ticked |= ImGui::Checkbox("deals hits", &deals);
            if (ticked) {
                box.flags = (solid ? ecs::collider_flags::solid : ecs::collider_flags::none) |
                    (takes ? ecs::collider_flags::takes_hits : ecs::collider_flags::none) |
                    (deals ? ecs::collider_flags::deals_hits : ecs::collider_flags::none);
                changed = true;
            }

            ImGui::Spacing();
            if (ImGui::SmallButton("Remove")) {
                removed = index;
            }
            ImGui::TreePop();
        }
        ImGui::PopID();
    }

    if (removed) {
        boxes.erase(boxes.begin() + static_cast<std::ptrdiff_t>(*removed));
        changed = true;
    }

    if (changed) {
        op_manager_->execute(std::make_unique<set_colliders_operation>(
            *engine_, *state_,
            set_colliders_params{.entity_name = state_->scene.selected_name, .boxes = std::move(boxes)}
        ));
    }

    ImGui::Dummy({220.0f, 0.0f});
    end_panel(*state_, panel_slot::right);
}

}  // namespace vw::sculptor
