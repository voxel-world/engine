module;

#include <imgui.h>

module vw.sculptor;

import std;

import vw.core;
import vw.world.content;
import vw.world;
import vw.gfx.window;
import vw.gfx;

namespace vw::sculptor {

fitting_panel::fitting_panel(
    engine_type& eng, app_state& st, fitting_service& fitting
)
    : engine_(&eng), state_(&st), fitting_(&fitting) {}

auto fitting_panel::render_part_(
    ecs::entity part, bool parent_hidden
) -> void {
    auto& world                = engine_->get_world();
    const fitting_state& shown = state_->fitting;
    const auto named           = shown.names.find(part);
    if (named == shown.names.end()) {
        return;
    }
    const std::string& name = named->second;

    bool part_shown = !shown.hidden_parts.contains(name);
    ImGui::PushID(name.c_str());
    ImGui::PushStyleVar(ImGuiStyleVar_FramePadding, ImVec2(1.f, 0.f));
    if (ImGui::Checkbox("##shown", &part_shown)) {
        std::vector<std::string> hidden{shown.hidden_parts.begin(), shown.hidden_parts.end()};
        if (part_shown) {
            std::erase(hidden, name);
        } else {
            hidden.push_back(name);
        }
        static_cast<void>(fitting_->set_hidden_parts(hidden));
    }
    ImGui::SetItemTooltip("%s", part_shown ? "Hide" : "Show");
    ImGui::PopStyleVar();
    ImGui::PopID();
    ImGui::SameLine();

    std::vector<ecs::entity> children;
    if (world.has<ecs::hierarchy_component>(part)) {
        for (const ecs::entity child : world.get<ecs::hierarchy_component>(part).children) {
            if (shown.names.contains(child)) {
                children.push_back(child);
            }
        }
    }

    const bool hidden = parent_hidden || !part_shown;
    if (hidden) {
        ImGui::PushStyleColor(ImGuiCol_Text, ImGui::GetStyle().Colors[ImGuiCol_TextDisabled]);
    }
    ImGuiTreeNodeFlags flags = ImGuiTreeNodeFlags_DefaultOpen | ImGuiTreeNodeFlags_SpanAvailWidth;
    if (children.empty()) {
        flags |= ImGuiTreeNodeFlags_Leaf | ImGuiTreeNodeFlags_NoTreePushOnOpen;
    }
    if (name == shown.node) {
        flags |= ImGuiTreeNodeFlags_Selected;
    }
    const std::string label = std::format("{}##fit.{}.{}", name, part.index, part.generation);
    const bool is_open      = ImGui::TreeNodeEx(label.c_str(), flags);
    if (hidden) {
        ImGui::PopStyleColor();
    }

    if (is_open && !children.empty()) {
        for (const ecs::entity child : children) {
            render_part_(child, hidden);
        }
        ImGui::TreePop();
    }
}

// см. docs/tools/sculptor-mcp.md#mcp-в-sculptor
auto fitting_panel::render(
    float
) -> void {
    bool still_open = true;
    begin_panel(*state_, panel_slot::right, "Fitting", &still_open);
    if (!still_open) {
        state_->ui.show_fitting = false;
    }

    const fitting_state& shown = state_->fitting;
    if (state_->file.filename.empty()) {
        ImGui::TextDisabled("Open the thing to fit first");
        end_panel(*state_, panel_slot::right);
        return;
    }

    if (chosen_for_ != state_->file.filename) {
        chosen_for_    = state_->file.filename;
        chosen_prefab_ = shown.prefab;
        chosen_point_ =
            shown.is_shown() ? std::format("{} : {}", shown.node, shown.socket) : std::string{};
        points_ = fitting_->sockets_of(chosen_prefab_);
    }

    ImGui::TextDisabled("Body to wear it on");
    if (ImGui::BeginCombo(
            "##fitting_prefab", chosen_prefab_.empty() ? "choose a prefab" : chosen_prefab_.c_str()
        )) {
        for (const std::string& name : list_prefabs()) {
            if (name == state_->file.filename) {
                continue;
            }
            if (ImGui::Selectable(name.c_str(), name == chosen_prefab_)) {
                chosen_prefab_ = name;
                chosen_point_.clear();
                points_ = fitting_->sockets_of(chosen_prefab_);
            }
        }
        ImGui::EndCombo();
    }

    if (ImGui::BeginCombo(
            "##fitting_socket", chosen_point_.empty() ? "choose a socket" : chosen_point_.c_str()
        )) {
        for (const fitting_point& point : points_) {
            const std::string label = std::format("{} : {}", point.node, point.socket);
            if (ImGui::Selectable(label.c_str(), label == chosen_point_)) {
                chosen_point_     = label;
                const auto fitted = fitting_->show(chosen_prefab_, point.node, point.socket);
                failure_          = fitted ? std::string{} : fitted.error();
            }
        }
        ImGui::EndCombo();
    }
    if (!failure_.empty()) {
        ImGui::TextWrapped("%s", failure_.c_str());
    }

    if (!shown.is_shown()) {
        end_panel(*state_, panel_slot::right);
        return;
    }

    ImGui::Spacing();
    ImGui::Separator();
    ImGui::Spacing();

    bool visible = shown.visible;
    if (ImGui::Checkbox("Body shown", &visible)) {
        fitting_->set_visible(visible);
    }
    ImGui::SameLine();
    if (ImGui::SmallButton("Remove")) {
        fitting_->hide();
        chosen_prefab_.clear();
        chosen_point_.clear();
        points_.clear();
        end_panel(*state_, panel_slot::right);
        return;
    }

    if (ImGui::SmallButton("Only the part it sits on")) {
        fitting_->show_only_fitted_part();
    }
    ImGui::SameLine();
    if (ImGui::SmallButton("All parts")) {
        static_cast<void>(fitting_->set_hidden_parts({}));
    }

    if (const auto root = shown.parts.find(shown.root); root != shown.parts.end()) {
        render_part_(root->second, !shown.visible);
    }

    end_panel(*state_, panel_slot::right);
}

}  // namespace vw::sculptor
