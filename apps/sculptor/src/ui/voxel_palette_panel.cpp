module;

#include <imgui.h>

module vw.sculptor;

import std;

import vw.core;
import vw.world;
import vw.gfx.window;
import vw.gfx;

namespace vw::sculptor {
namespace {

auto to_imvec4(
    color clr
) -> ImVec4 {
    return {
        static_cast<float>(clr.r()) / 255.0f,
        static_cast<float>(clr.g()) / 255.0f,
        static_cast<float>(clr.b()) / 255.0f,
        1.0f
    };
}

constexpr int32 swatches_per_row = 6;
constexpr float swatch_side      = 30.0f;
constexpr float unused_alpha     = 0.45f;
constexpr float panel_gap        = 8.0f;

}  // namespace

voxel_palette_panel::voxel_palette_panel(
    engine_type& eng, app_state& st
)
    : engine_(&eng), state_(&st) {}

auto voxel_palette_panel::swatch_(
    const color_def& type, int32 index_in_row
) -> void {
    if (index_in_row % swatches_per_row != 0) {
        ImGui::SameLine(0, 0);
    }

    ImGui::PushID(static_cast<int>(type.id.value));

    constexpr ImGuiColorEditFlags btn_flags =  //
        ImGuiColorEditFlags_NoAlpha |          //
        ImGuiColorEditFlags_NoPicker |         //
        ImGuiColorEditFlags_NoBorder;

    if (ImGui::ColorButton(
            "##voxel", to_imvec4(type.value), btn_flags, ImVec2(swatch_side, swatch_side)
        )) {
        state_->tool.selected_voxel = type.id;
    }
    ImGui::SetItemTooltip("%.*s", static_cast<int>(type.name.size()), type.name.data());

    ImGui::PopID();
}

auto voxel_palette_panel::render(
    [[maybe_unused]] float delta_time
) -> void {
    const voxel_catalog& registry = engine_->get_catalog();

    const tools active = state_->tool.selected_tool;
    const bool colour_in_use =
        active == tools::add_voxel || active == tools::paint_voxel || active == tools::color_picker;
    const bool material_in_use = active == tools::add_voxel || active == tools::material_brush;

    ImGui::PushStyleVar(ImGuiStyleVar_Alpha, colour_in_use ? 1.0f : unused_alpha);
    begin_panel(*state_, panel_slot::bottom, "Voxel Palette");

    const color_def& selected  = registry.colors.get(state_->tool.selected_voxel);
    const color selected_color = selected.value;

    ImGui::ColorButton(
        "##current_block",
        to_imvec4(selected_color),
        ImGuiColorEditFlags_NoAlpha | ImGuiColorEditFlags_NoPicker,
        ImVec2(swatch_side * static_cast<float>(swatches_per_row), 40.0f)
    );
    ImGui::Text("%.*s", static_cast<int>(selected.name.size()), selected.name.data());
    ImGui::Text(
        "#%02X%02X%02X  %u",
        selected_color.r(),
        selected_color.g(),
        selected_color.b(),
        selected.id.value
    );
    ImGui::Spacing();

    ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, ImVec2(0, 0));
    std::bitset<color_capacity> displayed;
    for (const color_group& group : registry.colors.groups()) {
        int32 in_row = 0;
        for (uint8 offset = 0; offset < group.count; ++offset) {
            const color_id& id = group.at(offset);
            if (!registry.colors.known(id)) {
                continue;
            }
            displayed.set(id.value);
            swatch_(registry.colors.get(id), in_row);
            ++in_row;
        }
    }
    int32 extra_in_row = 0;
    for (const color_def& definition : registry.colors.all()) {
        if (!definition.id.is_empty() &&             //
            registry.colors.known(definition.id) &&  //
            !displayed.test(definition.id.value)) {
            swatch_(definition, extra_in_row++);
        }
    }
    ImGui::PopStyleVar();

    const ImVec2 palette_at   = ImGui::GetWindowPos();
    const ImVec2 palette_size = ImGui::GetWindowSize();
    end_panel(*state_, panel_slot::bottom);
    ImGui::PopStyleVar();

    ImGui::PushStyleVar(ImGuiStyleVar_Alpha, material_in_use ? 1.0f : unused_alpha);
    ImGui::SetNextWindowPos(
        ImVec2(palette_at.x + palette_size.x + panel_gap, palette_at.y + palette_size.y),
        ImGuiCond_Always,
        ImVec2(0.0f, 1.0f)
    );
    constexpr ImGuiWindowFlags material_flags =  //
        ImGuiWindowFlags_NoCollapse |            //
        ImGuiWindowFlags_NoSavedSettings |       //
        ImGuiWindowFlags_NoMove |                //
        ImGuiWindowFlags_AlwaysAutoResize;
    ImGui::Begin("Material", nullptr, material_flags);
    for (const material_def& row : registry.materials.all()) {
        if (!registry.materials.known(row.id)) {
            continue;
        }
        ImGui::PushID(static_cast<int32>(row.id.value));
        const std::string label = row.name.empty() ?
            std::format("Material {}", static_cast<uint32>(row.id.value)) :
            row.name;
        if (ImGui::RadioButton(label.c_str(), state_->tool.selected_material == row.id)) {
            state_->tool.selected_material = row.id;
        }
        ImGui::PopID();
    }
    ImGui::End();
    ImGui::PopStyleVar();
}

}  // namespace vw::sculptor
