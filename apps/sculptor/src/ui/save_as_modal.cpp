module;

#include <imgui.h>

module vw.sculptor;

import std;

import vw.core;
import vw.world;
import vw.gfx.window;
import vw.gfx;

namespace vw::sculptor {

save_as_modal::save_as_modal(
    engine_type& eng, app_state& st, file_service& file_svc
)
    : engine_(&eng), state_(&st), file_service_(&file_svc) {}

auto save_as_modal::render(
    float
) -> void {
    if (state_->ui.need_save_as_modal) {
        ImGui::OpenPopup("Save As");
        state_->ui.need_save_as_modal = false;

        namespace fs = std::filesystem;
        fs::path current_path(state_->file.filename);
        filename_ = current_path.stem().string();

        error_.clear();
        need_overwrite_confirmation_ = false;
        has_overwrite_confirmation_  = false;
    }

    ImGuiWindowFlags dialog_flags =          //
        ImGuiWindowFlags_AlwaysAutoResize |  //
        ImGuiWindowFlags_NoMove;
    if (ImGui::BeginPopupModal("Save As", nullptr, dialog_flags)) {
        if (need_overwrite_confirmation_) {
            render_overwrite_confirmation();
        } else {
            render_save_form();
        }
        ImGui::EndPopup();
    }
}

auto save_as_modal::render_overwrite_confirmation() -> void {
    ImGui::TextColored(ImVec4{1.0f, 1.0f, 0.0f, 1.0f}, "Prefab already exists. Overwrite?");
    ImGui::Spacing();

    if (ImGui::Button("Yes")) {
        need_overwrite_confirmation_ = false;
        has_overwrite_confirmation_  = true;
        if (save_file_()) {
            ImGui::CloseCurrentPopup();
        }
    }
    ImGui::SameLine();
    if (ImGui::Button("No")) {
        need_overwrite_confirmation_ = false;
    }
}

auto save_as_modal::render_save_form() -> void {
    if (!error_.empty()) {
        ImGui::TextColored(ImVec4{1.0f, 0.0f, 0.0f, 1.0f}, "%s", error_.c_str());
        ImGui::Spacing();
    }

    imgui_input_text_string("Filename", filename_);

    ImGui::Spacing();

    if (filename_.empty()) {
        ImGui::BeginDisabled();
    }
    if (ImGui::Button("Save")) {
        if (save_file_()) {
            ImGui::CloseCurrentPopup();
        }
    }
    if (filename_.empty()) {
        ImGui::EndDisabled();
    }
    ImGui::SameLine();
    if (ImGui::Button("Cancel")) {
        ImGui::CloseCurrentPopup();
    }
}

auto save_as_modal::save_file_() -> bool {
    namespace fs = std::filesystem;

    fs::path filename(filename_);
    if (filename.extension() != ".vox") {
        filename.replace_extension("vox");
    }

    if (!has_overwrite_confirmation_) {
        const auto exists = vw::fs::exists(app_state::prefab_dir() / filename);
        if (!exists) {
            error_ = exists.error().describe();
            return false;
        }
        if (*exists) {
            need_overwrite_confirmation_ = true;
            return false;
        }
    }

    if (!file_service_->save_as(filename.generic_string())) {
        error_ = "Failed to save prefab.";
        return false;
    }

    return true;
}

}  // namespace vw::sculptor
