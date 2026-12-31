module;

#include <imgui.h>

module vw.atlas.window;

import std;
import vw.core;
import vw.game.worldgen;

namespace vw::atlas {
namespace {

auto slider_(
    const char* label, game::terrain_number_slot slot
) -> bool {
    ImGui::PushID(slot.key.data());
    bool changed = false;
    ImGui::SetNextItemWidth(146);
    if (const auto ptr = std::get_if<float32*>(&slot.value)) {
        const auto format = slot.max < 0.1F ? "%.5f" : slot.max >= 100.0F ? "%.1f" : "%.3f";
        changed           = ImGui::SliderFloat(
            label, *ptr, slot.min, slot.max, format, ImGuiSliderFlags_AlwaysClamp
        );
    } else {
        auto& value     = *std::get<int32*>(slot.value);
        const auto low  = static_cast<int32>(slot.min);
        const auto high = static_cast<int32>(slot.max);
        bool automatic  = value == 0;
        if (slot.automatic) {
            if (ImGui::Checkbox("Auto", &automatic)) {
                value   = automatic ? 0 : low;
                changed = true;
            }
            ImGui::SameLine();
            ImGui::SetNextItemWidth(88);
        }
        ImGui::BeginDisabled(automatic);
        int32 shown = automatic ? low : value;
        if (ImGui::SliderInt(
                label, &shown, low, high, automatic ? "-" : "%d", ImGuiSliderFlags_AlwaysClamp
            )) {
            value   = shown;
            changed = true;
        }
        ImGui::EndDisabled();
    }
    ImGui::PopID();
    return changed;
}

}  // namespace

auto edit_generation(
    game::terrain_params& terrain
) -> bool {
    bool changed     = false;
    const auto field = [&](std::string_view key, const char* label) {
        for (std::size_t i = 0; i < game::terrain_number_count(); ++i) {
            const auto slot = game::terrain_number(terrain, i);
            if (slot.key == key && slider_(label, slot)) {
                changed = true;
                return true;
            }
        }
        return false;
    };
    if (ImGui::CollapsingHeader("Regions", ImGuiTreeNodeFlags_DefaultOpen)) {
        field("region_spacing_voxels", "Spacing");
        field("region_stretch", "Stretch");
        field("region_jitter", "Jitter");
        field("region_warp_voxels", "Distortion");
        field("region_warp_frequency", "Warp frequency");
    }
    if (ImGui::CollapsingHeader("Terrain")) {
        field("height_scale", "Height scale");
        field("landscape_frequency", "Land frequency");
        field("relief_warp_voxels", "Distortion");
        field("relief_warp_frequency", "Warp frequency");
    }
    if (ImGui::CollapsingHeader("Biomes")) {
        field("moisture_frequency", "Moisture freq.");
        field("biome_blend", "Biome blend");
        field("tone_blend", "Tone blend");
    }
    if (ImGui::CollapsingHeader("Vegetation")) {
        changed |= ImGui::Checkbox("Plants", &terrain.plants);
        field("tree_density", "Trees");
        field("grass_density", "Grass");
    }
    if (ImGui::CollapsingHeader("Caves")) {
        changed |= ImGui::Checkbox("Generate caves", &terrain.caves);
        field("cave_density", "Density");
        field("cave_depth_chunks", "Depth (chunks)");
        field("cave_branching", "Branching");
    }
    if (ImGui::CollapsingHeader("Dungeons", ImGuiTreeNodeFlags_DefaultOpen)) {
        if (field("dungeons_min", "Min per region"))
            terrain.dungeons_max = std::max(terrain.dungeons_max, terrain.dungeons_min);
        if (field("dungeons_max", "Max per region"))
            terrain.dungeons_min = std::min(terrain.dungeons_max, terrain.dungeons_min);
        field("dungeon_floors", "Floors");
        field("dungeon_rooms", "Rooms / floor");
        field("dungeon_branching", "Branching");
    }
    if (ImGui::CollapsingHeader("Surface structures")) {
        field("ruins_density", "Ruins");
        field("graveyard_density", "Graveyards");
    }
    return changed;
}

}  // namespace vw::atlas
