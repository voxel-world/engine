module;

#include <imgui.h>

module vw.testbed;

import std;
import vw.core;
import vw.world;
import vw.game.worldgen;
import vw.game.world_options;
import vw.gfx;

namespace vw::testbed {

terrain_lab_scene::terrain_lab_scene(
    testbed_app& stand, const arg_reader&
)
    : scene{stand}
    , file_{stand.world_config().file}
    , params_{stand.terrain_params()}
    , status_{std::format("loaded {}", file_.generic_string())} {}

auto terrain_lab_scene::reload_() -> void {
    auto loaded = game::load_terrain_settings(
        file_, stand().world().catalog(), stand().world_config().base()
    );
    if (!loaded) {
        status_ = loaded.error();
        return;
    }
    status_ = std::format("loaded {}", file_.generic_string());
    params_ = std::move(*loaded);
    rebuild_();
}

auto terrain_lab_scene::save_() -> void {
    const auto saved = game::save_terrain_settings(file_, params_, stand().world().catalog());
    status_          = saved ? std::format("saved {}", file_.generic_string()) : saved.error();
}

auto terrain_lab_scene::tick(
    float32 delta_time
) -> void {
    if (since_edit_ < 0.0F) {
        return;
    }
    since_edit_ += delta_time;
    if (live_ && since_edit_ >= rebuild_after_seconds_ &&
        !ImGui::IsMouseDown(ImGuiMouseButton_Left)) {
        rebuild_();
    }
}

auto terrain_lab_scene::voxel_combo_(
    const char* label, color_id& value
) -> bool {
    const auto& voxels = stand().world().catalog();
    bool changed       = false;
    if (ImGui::BeginCombo(label, std::string{voxels.colors.get(value).name}.c_str())) {
        for (const auto& type : voxels.colors.all()) {
            if (type.id == color_ids::air || !voxels.colors.known(type.id)) {
                continue;
            }
            const std::string name{type.name};
            if (ImGui::Selectable(name.c_str(), type.id == value)) {
                value   = type.id;
                changed = true;
            }
        }
        ImGui::EndCombo();
    }
    return changed;
}

auto terrain_lab_scene::world_ui_() -> bool {
    bool changed = false;

    ImGui::Text("seed %u", stand().world_config().settings.seed);

    for (std::size_t at = 0; at < game::terrain_flag_count(); ++at) {
        const std::string label{game::terrain_flag_key(at)};
        changed |= ImGui::Checkbox(label.c_str(), &game::terrain_flag(params_, at));
    }

    for (std::size_t at = 0; at < game::terrain_number_count(); ++at) {
        const auto slot = game::terrain_number(params_, at);
        const std::string label{slot.key};
        if (auto* const* whole = std::get_if<int32*>(&slot.value)) {
            if (slot.automatic) {
                bool automatic = **whole == 0;
                if (ImGui::Checkbox(("auto " + label).c_str(), &automatic)) {
                    **whole = automatic ? 0 : static_cast<int32>(slot.min);
                    changed = true;
                }
                if (automatic)
                    continue;
            }
            if (ImGui::SliderInt(
                    label.c_str(),
                    *whole,
                    static_cast<int32>(slot.min),
                    static_cast<int32>(slot.max),
                    "%d",
                    ImGuiSliderFlags_AlwaysClamp
                )) {
                if (*whole == &params_.dungeons_min)
                    params_.dungeons_max = std::max(params_.dungeons_min, params_.dungeons_max);
                else if (*whole == &params_.dungeons_max)
                    params_.dungeons_min = std::min(params_.dungeons_min, params_.dungeons_max);
                changed = true;
            }
        } else {
            changed |= ImGui::SliderFloat(
                label.c_str(),
                std::get<float32*>(slot.value),
                slot.min,
                slot.max,
                "%.4g",
                ImGuiSliderFlags_AlwaysClamp
            );
        }
    }
    return changed;
}

auto terrain_lab_scene::biome_ui_(
    game::terrain_biome& biome
) -> bool {
    bool changed = false;

    game::visit_biome_fields(biome, [&](std::string_view key, auto& value, auto... range) {
        const std::string label{key};
        using field_type = std::remove_cvref_t<decltype(value)>;
        if constexpr (std::is_same_v<field_type, float32>) {
            const auto [min, max] = std::array{range...};
            changed |= ImGui::SliderFloat(label.c_str(), &value, min, max, "%.4g");
        } else if constexpr (std::is_same_v<field_type, int32>) {
            const auto [min, max] = std::array{range...};
            changed |= ImGui::SliderInt(
                label.c_str(), &value, static_cast<int32>(min), static_cast<int32>(max)
            );
        } else if constexpr (std::is_same_v<field_type, color_id>) {
            changed |= voxel_combo_(label.c_str(), value);
        } else {
            changed |= ramp_ui_(label.c_str(), value);
        }
    });

    if (ImGui::Button("back to the code values")) {
        biome   = game::stock_biome(biome);
        changed = true;
    }
    return changed;
}

auto terrain_lab_scene::ramp_ui_(
    const char* label, game::tone_ramp& ramp
) -> bool {
    bool changed = false;
    ImGui::PushID(label);
    if (ImGui::TreeNode(label)) {
        const auto row = std::ranges::find(color_ids::groups, ramp.row.first, &color_group::first);
        const std::string current{row == color_ids::groups.end() ? "?" : row->name};
        if (ImGui::BeginCombo("row", current.c_str())) {
            for (const auto& group : color_ids::groups) {
                const std::string name{group.name};
                if (ImGui::Selectable(name.c_str(), group.first == ramp.row.first)) {
                    ramp.row = color_span{group.first.value, group.count};
                    changed  = true;
                }
            }
            ImGui::EndCombo();
        }

        const auto last = static_cast<float32>(ramp.row.count - 1);
        changed |= ImGui::SliderFloat("from", &ramp.from, 0.0F, last, "%.1f");
        changed |= ImGui::SliderFloat("to", &ramp.to, 0.0F, last, "%.1f");
        changed |=
            ImGui::SliderFloat("spot_frequency", &ramp.spot_frequency, 0.0005F, 0.05F, "%.4g");
        changed |= ImGui::SliderFloat("spot_contrast", &ramp.spot_contrast, 0.5F, 6.0F, "%.2f");
        ImGui::TreePop();
    }
    ImGui::PopID();
    return changed;
}

auto terrain_lab_scene::focus_ui_() -> bool {
    bool changed = false;

    std::vector<std::string> names{"every biome"};
    for (const auto& biome : params_.biomes) {
        names.push_back(std::format("only {}", game::biome_name(biome)));
    }
    const int32 shown = std::clamp(biome_ + 1, 0, static_cast<int32>(names.size()) - 1);
    if (ImGui::BeginCombo("show", names[static_cast<std::size_t>(shown)].c_str())) {
        for (std::size_t index = 0; index < names.size(); ++index) {
            if (ImGui::Selectable(names[index].c_str(), static_cast<int32>(index) == shown)) {
                biome_  = static_cast<int32>(index) - 1;
                changed = true;
            }
        }
        ImGui::EndCombo();
    }
    return changed;
}

auto terrain_lab_scene::shown_() const -> game::terrain_params {
    auto shown = params_;
    if (biome_ >= 0 && biome_ < static_cast<int32>(shown.biomes.size())) {
        shown.biomes = {shown.biomes[static_cast<std::size_t>(biome_)]};
    }
    return shown;
}

auto terrain_lab_scene::rebuild_() -> void {
    stand().rebuild_terrain(shown_());
    since_edit_ = -1.0F;
}

auto terrain_lab_scene::ui() -> void {
    const ImGuiViewport* viewport = ImGui::GetMainViewport();
    ImGui::SetNextWindowPos(
        ImVec2(
            viewport->WorkPos.x + viewport->WorkSize.x - 10.0F,
            viewport->WorkPos.y + viewport->WorkSize.y - 10.0F
        ),
        ImGuiCond_FirstUseEver,
        ImVec2(1.0F, 1.0F)
    );
    ImGui::SetNextWindowSize(ImVec2(440.0F, viewport->WorkSize.y * 0.55F), ImGuiCond_FirstUseEver);
    if (!ImGui::Begin("Terrain generation")) {
        ImGui::End();
        return;
    }

    ImGui::TextWrapped("%s", status_.c_str());
    ImGui::Checkbox("rebuild while editing", &live_);
    ImGui::SameLine();
    if (ImGui::Button("rebuild")) {
        rebuild_();
    }
    ImGui::SameLine();
    if (ImGui::Button("save")) {
        save_();
    }
    ImGui::SameLine();
    if (ImGui::Button("reload")) {
        reload_();
    }

    bool changed = focus_ui_();

    if (ImGui::CollapsingHeader("World")) {
        changed |= world_ui_();
    }

    for (std::size_t index = 0; index < params_.biomes.size(); ++index) {
        auto& biome = params_.biomes[index];
        const std::string header =
            std::format("Biome {}###biome{}", game::biome_name(biome), index);
        if (ImGui::CollapsingHeader(header.c_str())) {
            ImGui::PushID(static_cast<int>(index));
            changed |= biome_ui_(biome);
            ImGui::PopID();
        }
    }

    if (changed) {
        since_edit_ = 0.0F;
    }

    ImGui::End();
}

}  // namespace vw::testbed
