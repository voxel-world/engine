module;

#include <imgui.h>
#include <sculptor_version.h>

module vw.sculptor;

import std;

import vw.core;
import vw.gfx.window;
import vw.world.content;
import vw.world;
import vw.gfx;

namespace vw::sculptor {

app::app(
    engine_type& eng, const launch_options& options
)
    : gfx::app(eng)
    , camera_controller_(0.1f, 5.0f)

    , model_library_(
          eng.get_world().resource<vw::content::model_registry>(),
          eng.get_voxel_registry(),
          app_state::asset_root_name,
          vw::content::model_library_mode::editor_document
      )
    , file_service_(eng, state_, model_library_, op_manager_)
    , clip_service_(eng, state_, op_manager_)
    , playback_service_(eng, state_)
    , keyframe_service_(eng, state_, op_manager_)
    , fsm_service_(eng, state_, model_library_, op_manager_, clip_service_)
    , clipboard_service_(eng, state_, op_manager_)
    , node_service_(eng, state_, model_library_, op_manager_, clip_service_)
    , volume_service_(eng, state_, op_manager_, file_service_, clip_service_)
    , view_service_(eng, state_)
    , preview_service_(eng, state_, model_library_)
    , fitting_service_(eng, state_, model_library_)
    , asset_service_(eng, state_)

    , menu_bar_(eng, state_, op_manager_, file_service_, clipboard_service_, view_service_)
    , breadcrumb_bar_(eng, state_, clip_service_)
    , tool_panel_(state_)
    , selection_panel_(state_, clipboard_service_)
    , paste_panel_(state_, clipboard_service_)
    , gizmo_panel_(state_)
    , voxel_palette_panel_(eng, state_)
    , entity_properties_panel_(eng, state_, op_manager_, model_library_)
    , socket_panel_(eng, state_, op_manager_, preview_service_)
    , fitting_panel_(eng, state_, fitting_service_)
    , collider_panel_(eng, state_, op_manager_)
    , keyframe_properties_panel_(eng, state_, op_manager_, keyframe_service_)
    , entity_tree_panel_(eng, state_, op_manager_, model_library_)
    , timeline_panel_(eng, state_, op_manager_, clip_service_, keyframe_service_)
    , fsm_panel_(state_, op_manager_, fsm_service_)
    , startup_modal_(eng, state_)
    , new_file_modal_(state_, file_service_)
    , open_file_modal_(state_, file_service_)
    , save_as_modal_(eng, state_, file_service_)
    , unsaved_changes_modal_(state_, file_service_)
    , rename_model_modal_(eng, state_, file_service_)
    , add_machine_modal_(eng, state_, op_manager_, fsm_service_)
    , shortcuts_modal_(state_)
    , create_clip_modal_(eng, state_, op_manager_)
    , open_clip_modal_(eng, state_, clip_service_) {
    init_asset_dirs_();
    if (auto layers = ecs::layer_table::load(
            std::filesystem::path{app_state::asset_root_name} / "data" / "layers.json"
        )) {
        eng.get_world().resource<ecs::layer_table>() = std::move(*layers);
    } else {
        log::warn("the layer table is refused: {}", layers.error());
    }

    auto& window   = eng.get_window();
    auto& camera   = eng.get_camera();
    auto& renderer = eng.get_renderer();

    tools_[tools::select_entity]  = std::make_unique<select_entity_tool>(eng, state_, op_manager_);
    tools_[tools::add_voxel]      = std::make_unique<add_voxel_tool>(eng, state_, op_manager_);
    tools_[tools::remove_voxel]   = std::make_unique<remove_voxel_tool>(eng, state_, op_manager_);
    tools_[tools::paint_voxel]    = std::make_unique<paint_tool>(eng, state_, op_manager_);
    tools_[tools::material_brush] = std::make_unique<material_brush_tool>(eng, state_, op_manager_);
    tools_[tools::color_picker]   = std::make_unique<color_picker_tool>(eng, state_, op_manager_);
    tools_[tools::move_pivot]     = std::make_unique<move_pivot_tool>(eng, state_, op_manager_);
    tools_[tools::select_box]     = std::make_unique<select_box_tool>(eng, state_, op_manager_);
    tools_[tools::place_paste]    = std::make_unique<place_paste_tool>(eng, state_, op_manager_);
    tools_[tools::pose]           = std::make_unique<pose_tool>(eng, state_, op_manager_);

    camera_controller_.setup(window, camera);
    camera_controller_.set_camera_speed(20.f);

    window.sub<plat::key_press_event>([this](const plat::key_press_event& ev) -> bool {
        handle_key_press(ev);
        return true;
    });

    window.sub<plat::window_close_event>([this](const plat::window_close_event&) -> bool {
        get_engine().shutdown();
        return true;
    });

    window.sub<plat::mouse_move_event>([this](const plat::mouse_move_event& ev) -> bool {
        handle_mouse_move(ev);
        return true;
    });
    window.sub<plat::mouse_press_event>([this](const plat::mouse_press_event& ev) -> bool {
        handle_mouse_press(ev);
        return true;
    });
    window.sub<plat::mouse_release_event>([this](const plat::mouse_release_event& ev) -> bool {
        handle_mouse_release(ev);
        return true;
    });

    camera.set_position({25.0f, 25.0f, 25.0f});
    camera.set_rotation(-30.0f, -135.0f);

    renderer.set_clear_color(vec4f{0.15f, 0.27f, 0.45f, 1.0f});

    auto& dir_light_settings     = renderer.get_directional_light_settings();
    dir_light_settings.direction = math::normalize(vec3f{+0.4f, -1.0f, +0.4f});

    if (options.mcp_port) {
        start_mcp_(*options.mcp_port);
    }
}

auto app::start_mcp_(
    uint16 port
) -> void {
    mcp_server_ = std::make_unique<mcp::server>(
        port,
        mcp::editor_bindings{
            .engine     = &get_engine(),
            .state      = &state_,
            .operations = &op_manager_,
            .files      = &file_service_,
            .nodes      = &node_service_,
            .volumes    = &volume_service_,
            .clips      = &clip_service_,
            .machines   = &fsm_service_,
            .views      = &view_service_,
            .previews   = &preview_service_,
            .fitting    = &fitting_service_,
            .assets     = &asset_service_,
        }
    );
    state_.mcp = mcp_server_->status();

    if (!state_.mcp.listening) {
        log::error("MCP server is not listening: {}", state_.mcp.failure);
    }
}

app::~app() {
    clipboard_service_.cancel_paste();
    op_manager_.clear();
    state_.file.candidate_versions.clear();
    state_.scene.clear_entities(get_engine().get_world());
    state_.sockets.clear_all(get_engine().get_world());
    state_.fitting.clear(get_engine().get_world());
}

auto app::update(
    float
) -> void {
    if (mcp_server_) {
        mcp_server_->poll();
        state_.mcp = mcp_server_->status();
    }
    fitting_service_.follow_document();

    if (state_.anim.machines_running && !state_.ctx.in_fsm()) {
        clip_service_.stop_machines();
    }
    if (state_.anim.machines_running && !ImGui::IsAnyItemActive()) {
        fsm_service_.sync_run();
    }

    file_service_.collect_dirty_models();
    prune_contexts_();
    clipboard_service_.sync();
    refresh_volume_bounds_();
    sync_visibility_();

    if (!state_.ctx.allows_tool(state_.tool.selected_tool)) {
        state_.tool.selected_tool = state_.ctx.default_tool();
    }

    if (state_.tool.selected_tool != active_tool_) {
        active_tool_ = state_.tool.selected_tool;
        tools_[active_tool_]->on_activate();
    }
}

auto app::render(
    float delta_time
) -> void {
    camera_controller_.update(delta_time);

    auto& renderer = get_engine().get_renderer();
    renderer.draw_line(vec3f{0, 0, 0}, vec3f{100, 0, 0}, colors::blue_8);
    renderer.draw_line(vec3f{0, 0, 0}, vec3f{0, 100, 0}, colors::green_8);
    renderer.draw_line(vec3f{0, 0, 0}, vec3f{0, 0, 100}, colors::red_8);

    render_volume_overlay_();
    render_collider_overlay_();

    state_.ui.left_offset   = 0.f;
    state_.ui.bottom_offset = 0.f;
    state_.ui.right_offset  = 0.f;

    if (state_.ui.need_enter_machine.has_value()) {
        static_cast<void>(fsm_service_.enter(*state_.ui.need_enter_machine));
        state_.ui.need_enter_machine.reset();
    }

    update_animation_context_();

    menu_bar_.render(delta_time);
    breadcrumb_bar_.render(delta_time);

    render_panels_(delta_time);

    startup_modal_.render(delta_time);
    unsaved_changes_modal_.render();
    new_file_modal_.render(delta_time);
    open_file_modal_.render(delta_time);
    save_as_modal_.render(delta_time);
    rename_model_modal_.render();
    add_machine_modal_.render();

    if (state_.ui.need_create_clip_modal) {
        state_.ui.need_create_clip_modal = false;
        create_clip_modal_.open();
    }
    create_clip_modal_.render(delta_time);

    if (state_.ui.need_load_clip_modal) {
        state_.ui.need_load_clip_modal = false;
        open_clip_modal_.open();
    }
    open_clip_modal_.render();

    if (state_.ui.need_shortcuts_modal) {
        state_.ui.need_shortcuts_modal = false;
        shortcuts_modal_.open();
    }
    shortcuts_modal_.render();

    handle_animation_actions_();

    if (state_.ctx.allows_tool(active_tool_)) {
        tools_[active_tool_]->render(delta_time);
    }

    if (state_.file.filename != prev_filename_ ||
        state_.file.has_unsaved_changes != prev_unsaved_state_ ||
        state_.anim.selected_clip_name != prev_clip_name_ ||
        state_.anim.has_any_unsaved_clip() != prev_clip_unsaved_state_ ||
        state_.ctx.in_clip() != prev_in_clip_) {
        prev_filename_           = state_.file.filename;
        prev_unsaved_state_      = state_.file.has_unsaved_changes;
        prev_clip_name_          = state_.anim.selected_clip_name;
        prev_clip_unsaved_state_ = state_.anim.has_any_unsaved_clip();
        prev_in_clip_            = state_.ctx.in_clip();
        update_title_();
    }

    // см. docs/tools/sculptor-mcp.md#mcp-в-sculptor
    constexpr ImGuiPopupFlags any_popup =
        ImGuiPopupFlags_AnyPopupId | ImGuiPopupFlags_AnyPopupLevel;
    const bool dialog_open = !state_.ui.startup_modal_open &&
        ImGui::IsPopupOpen(static_cast<const char*>(nullptr), any_popup);
    state_.activity.busy_reason = ImGui::IsAnyMouseDown() ?
        "a mouse button is held in the editor; try again in a moment" :
        ImGui::IsAnyItemActive() ?
        "a field is being edited in the editor; try again in a moment" :
        dialog_open ?
        "a dialog is open in the editor; close it first" :
        std::string_view{};

#if 0
    ImGui::Begin("Shadow Map Debug");
    ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, ImVec2(0, 0));
    for (uint32 i = 0; i < gfx::shadow_map::cascade_count; ++i) {
        void* shadow_map_texture_id = renderer.get_shadow_map_texture_id(i);
        ImGui::Image(
            reinterpret_cast<ImTextureID>(shadow_map_texture_id),
            ImVec2(256, 256),
            ImVec2(0, 0),
            ImVec2(1, 1),
            ImVec4(1, 1, 1, 1),
            ImVec4(0, 0, 0, 0)
        );
        if (i % 2 == 0) {
            ImGui::SameLine();
        }
    }
    ImGui::PopStyleVar();
    ImGui::End();
#endif
}

auto app::render_panels_(
    float delta_time
) -> void {
    if (state_.ctx.shows(panels::gizmo)) {
        gizmo_panel_.render(delta_time);
    }
    if (state_.ctx.shows(panels::tools)) {
        tool_panel_.render(delta_time);
    }
    if (state_.ctx.shows(panels::selection)) {
        selection_panel_.render(delta_time);
    }
    if (state_.ctx.shows(panels::paste)) {
        paste_panel_.render(delta_time);
    }

    if (state_.ctx.shows(panels::timeline) && state_.ui.show_timeline) {
        timeline_panel_.render(delta_time);
    }
    if (state_.ctx.shows(panels::palette)) {
        voxel_palette_panel_.render(delta_time);
    }

    if (state_.ctx.shows(panels::properties)) {
        entity_properties_panel_.render(delta_time);
    }
    if (state_.ctx.shows(panels::entity_tree)) {
        entity_tree_panel_.render(delta_time);
    }
    if (state_.ctx.shows(panels::sockets) && state_.ui.show_sockets) {
        socket_panel_.render(delta_time);
    }
    if (state_.ui.show_fitting) {
        fitting_panel_.render(delta_time);
    }
    if (state_.ctx.shows(panels::colliders) && state_.ui.show_colliders) {
        collider_panel_.render(delta_time);
    }

    if (state_.ctx.shows(panels::fsm)) {
        fsm_panel_.render(delta_time);
    }
    if (state_.ctx.shows(panels::keyframe)) {
        keyframe_properties_panel_.render(delta_time);
    }
}

auto app::handle_key_press(
    const plat::key_press_event& ev
) -> void {
    const auto& io = ImGui::GetIO();

    const bool really_want_keyboard =  //
        ImGui::IsAnyItemActive() || ImGui::IsAnyItemFocused();
    if ((io.WantCaptureKeyboard && really_want_keyboard) || camera_movement_enabled_) {
        return;
    }

    constexpr ImGuiPopupFlags any_popup =
        ImGuiPopupFlags_AnyPopupId | ImGuiPopupFlags_AnyPopupLevel;
    if (ImGui::IsPopupOpen(static_cast<const char*>(nullptr), any_popup)) {
        return;
    }

    if (const auto cmd = match(ev)) {
        run_command_(*cmd);
    }

    if (state_.ctx.allows_tool(active_tool_)) {
        tools_[active_tool_]->on_key_press(ev);
    }
}

auto app::run_command_(
    command cmd
) -> void {
    if (!is_available(cmd, state_)) {
        return;
    }

    if (const auto tool = tool_of(cmd); tool != tools::invalid) {
        state_.tool.selected_tool = tool;
        return;
    }

    switch (cmd) {
        case command::undo:
            op_manager_.undo();
            break;
        case command::redo:
            op_manager_.redo();
            break;

        case command::select_all:
            clipboard_service_.select_all();
            break;
        case command::copy:
            clipboard_service_.copy();
            break;
        case command::cut:
            clipboard_service_.cut();
            break;
        case command::paste:
            clipboard_service_.begin_paste();
            break;
        case command::erase_selection:
            clipboard_service_.erase();
            break;
        case command::confirm:
            clipboard_service_.apply_paste();
            break;

        case command::cancel:
            cancel_();
            break;

        case command::file_new:
            state_.ui.need_new_file_modal = true;
            break;
        case command::file_open:
            state_.ui.need_open_file_modal = true;
            break;

        case command::file_save:
            if (state_.ctx.in_clip() && !state_.anim.selected_clip_name.empty()) {
                state_.ui.need_save_clip = true;
            } else if (state_.ctx.in_fsm() && state_.fsm.is_open()) {
                if (const auto saved = fsm_service_.save_open(); !saved) {
                    log::error("{}", saved.error());
                }
            } else {
                static_cast<void>(file_service_.save());
            }
            break;

        case command::file_save_as:
            state_.ui.need_save_as_modal = true;
            break;

        case command::gizmo_move:
            state_.tool.gizmo = gizmo_mode::translate;
            break;
        case command::gizmo_rotate:
            state_.tool.gizmo = gizmo_mode::rotate;
            break;
        case command::gizmo_scale:
            state_.tool.gizmo = gizmo_mode::scale;
            break;

        case command::toggle_sockets:
            state_.ui.show_sockets ^= true;
            break;
        case command::toggle_fitting:
            state_.ui.show_fitting ^= true;
            break;
        case command::toggle_fitting_body:
            fitting_service_.set_visible(!state_.fitting.visible);
            break;
        case command::enter_animation:
            state_.ui.need_enter_animation = true;
            break;
        case command::toggle_timeline:
            state_.ui.show_timeline ^= true;
            break;

        case command::view_toggle_projection:
            view_service_.toggle_projection();
            break;
        case command::view_from_plus_z:
            view_service_.look_from(view_side::plus_z);
            break;
        case command::view_from_minus_z:
            view_service_.look_from(view_side::minus_z);
            break;
        case command::view_from_plus_x:
            view_service_.look_from(view_side::plus_x);
            break;
        case command::view_from_minus_x:
            view_service_.look_from(view_side::minus_x);
            break;
        case command::view_from_plus_y:
            view_service_.look_from(view_side::plus_y);
            break;
        case command::view_from_minus_y:
            view_service_.look_from(view_side::minus_y);
            break;
        case command::view_from_iso:
            view_service_.look_from(view_side::iso);
            break;

        case command::play_pause:
            state_.anim.need_toggle_playback = true;
            break;
        case command::step_back:
            state_.anim.need_step_backward = true;
            break;
        case command::step_forward:
            state_.anim.need_step_forward = true;
            break;

        case command::record_key:
            keyframe_service_.record_pose(false);
            break;
        case command::record_key_all:
            keyframe_service_.record_pose(true);
            break;
        case command::prev_key:
            keyframe_service_.step_to_key(false);
            break;
        case command::next_key:
            keyframe_service_.step_to_key(true);
            break;

        case command::tool_select:
        case command::tool_add_voxel:
        case command::tool_remove_voxel:
        case command::tool_paint:
        case command::tool_material_brush:
        case command::tool_color_picker:
        case command::tool_move_pivot:
        case command::tool_select_box:
        case command::tool_pose:
            break;
    }
}

auto app::cancel_() -> void {
    if (state_.ctx.in_paste()) {
        clipboard_service_.cancel_paste();
        return;
    }

    if (state_.ctx.allows_volume_edit()) {
        clipboard_service_.deselect();
        return;
    }

    const bool mid_gesture =
        get_engine().get_window().is_mouse_button_pressed(plat::mouse::buttons::LEFT);
    if (mid_gesture) {
        return;
    }

    if (state_.ctx.in_clip() &&
        state_.anim.selected_keyframe_id != vw::content::invalid_keyframe_id) {
        state_.anim.selected_keyframe_id = vw::content::invalid_keyframe_id;
        return;
    }

    if (state_.ctx.in_prefab() || state_.ctx.in_clip()) {
        state_.scene.selected_name.clear();
        state_.anim.selected_track_name.clear();
    }
}

auto app::handle_mouse_move(
    const plat::mouse_move_event& ev
) -> void {
    const auto& io = ImGui::GetIO();
    if (io.WantCaptureMouse) {
        return;
    }

    if (!camera_movement_enabled_ && state_.ctx.allows_tool(active_tool_)) {
        tools_[active_tool_]->on_mouse_move(ev);
    }
}

auto app::handle_mouse_press(
    const plat::mouse_press_event& ev
) -> void {
    auto& io = ImGui::GetIO();
    if (io.WantCaptureMouse) {
        return;
    }

    if (!camera_movement_enabled_ && ev.button == plat::mouse::buttons::RIGHT) {
        camera_movement_enabled_ = true;
        camera_controller_.set_mouse_captured(camera_movement_enabled_);
        camera_controller_.set_keyboard_control_enabled(camera_movement_enabled_);

        io.ConfigFlags |= ImGuiConfigFlags_NoMouse | ImGuiConfigFlags_NoKeyboard;

        ImGui::CloseCurrentPopup();
        ImGui::SetWindowFocus(nullptr);

        io.MousePos = ImVec2(-FLT_MAX, -FLT_MAX);
    }

    if (!camera_movement_enabled_ && state_.ctx.allows_tool(active_tool_)) {
        tools_[active_tool_]->on_mouse_press(ev);
    }
}

auto app::handle_mouse_release(
    const plat::mouse_release_event& ev
) -> void {
    auto& io = ImGui::GetIO();
    if (io.WantCaptureMouse) {
        return;
    }

    if (camera_movement_enabled_ && ev.button == plat::mouse::buttons::RIGHT) {
        camera_movement_enabled_ = false;
        camera_controller_.set_mouse_captured(camera_movement_enabled_);
        camera_controller_.set_keyboard_control_enabled(camera_movement_enabled_);

        io.ConfigFlags &= ~(ImGuiConfigFlags_NoMouse | ImGuiConfigFlags_NoKeyboard);
    }

    if (!camera_movement_enabled_ && state_.ctx.allows_tool(active_tool_)) {
        tools_[active_tool_]->on_mouse_release(ev);
    }
}

auto app::update_animation_context_() -> void {
    if (state_.ui.need_save_clip) {
        state_.ui.need_save_clip = false;
        if (!state_.anim.selected_clip_name.empty()) {
            static_cast<void>(clip_service_.save_clip(state_.anim.selected_clip_name));
        }
    }

    if (state_.ui.need_enter_animation) {
        state_.ui.need_enter_animation = false;
        if (!state_.anim.selected_clip_name.empty()) {
            clip_service_.enter_animation_mode();
            state_.ui.show_timeline = true;
        }
    }

    if (state_.ctx.in_clip() && state_.anim.selected_clip_name.empty()) {
        clip_service_.force_exit_animation_mode();
    }
}

auto app::handle_animation_actions_() -> void {
    if (state_.anim.need_toggle_playback) {
        state_.anim.need_toggle_playback = false;
        playback_service_.toggle_playback();
    }

    if (state_.anim.need_stop_playback) {
        state_.anim.need_stop_playback = false;
        playback_service_.stop_playback();
    }

    if (state_.anim.need_record_key) {
        state_.anim.need_record_key = false;
        keyframe_service_.record_pose(false);
    }

    if (state_.anim.need_record_key_all) {
        state_.anim.need_record_key_all = false;
        keyframe_service_.record_pose(true);
    }

    if (state_.anim.need_delete_keyframe) {
        state_.anim.need_delete_keyframe = false;
        keyframe_service_.delete_keyframe();
    }
}

auto app::update_title_() -> void {
    std::string title;
    if (state_.file.filename.empty()) {
        title = std::format("Sculptor {}-{}", version_string, VW_APP_BUILD_TYPE);
    } else {
        auto filename_suffix = state_.file.has_unsaved_changes ? "*" : "";
        title                = std::format(
            "Sculptor {}-{} | {}{}",
            version_string,
            VW_APP_BUILD_TYPE,
            state_.file.filename,
            filename_suffix
        );

        if (!state_.anim.selected_clip_name.empty()) {
            auto clip_suffix =
                state_.anim.has_unsaved_clip(state_.anim.selected_clip_name) ? "*" : "";
            title += std::format(" | {}.voxa{}", state_.anim.selected_clip_name, clip_suffix);
        }

        if (state_.ctx.in_clip()) {
            title += " | ANIMATION";
        }
        if (state_.file.has_unsaved_changes) {
            title += " | UNSAVED CHANGES";
        }
    }
    get_engine().get_window().set_title(title);
}

auto app::prune_contexts_() -> void {
    auto& stack = state_.ctx.stack;

    const auto machine_count = fsm_service_.machines().size();

    const auto gone = [this, machine_count](const edit_context& ctx) {
        if (ctx.kind == edit_kind::fsm) {
            return ctx.layer >= machine_count;
        }
        const bool names_volume = ctx.kind == edit_kind::model || ctx.kind == edit_kind::paste;
        return names_volume && !state_.scene.name_to_entity.contains(ctx.node_name);
    };

    const auto it = std::ranges::find_if(stack, gone);
    if (it != stack.end()) {
        stack.erase(it, stack.end());
    }
}

auto app::sync_visibility_() -> void {
    auto& scene = state_.scene;

    std::erase_if(scene.hidden_nodes, [&scene](const std::string& name) {
        return !scene.name_to_entity.contains(name);
    });

    const auto root = scene.name_to_entity.find(scene.root_name);
    if (root == scene.name_to_entity.end()) {
        return;
    }

    auto& world = get_engine().get_world();

    const auto edited = state_.ctx.shows_volume() ? state_.ctx.node_name() : std::string_view{};

    std::vector<std::pair<ecs::entity, bool>> pending{{root->second, false}};

    while (!pending.empty()) {
        const auto [ent, inherited] = pending.back();
        pending.pop_back();

        bool hidden      = inherited;
        bool is_edited   = false;
        const auto named = scene.entity_to_name.find(ent);
        if (named != scene.entity_to_name.end()) {
            hidden    = hidden || scene.hidden_nodes.contains(named->second);
            is_edited = !edited.empty() && named->second == edited;
        }

        const bool paste_base = state_.paste.active() && named != scene.entity_to_name.end() &&
            named->second == state_.paste.node_name;
        const bool shown = (!hidden || is_edited || ent == state_.paste.preview) && !paste_base;
        if (world.has<ecs::model_component>(ent) &&
            world.get<ecs::model_component>(ent).visible != shown) {
            world.edit<ecs::model_component>(ent).visible = shown;
        }

        if (world.has<ecs::hierarchy_component>(ent)) {
            for (const auto child : world.get<ecs::hierarchy_component>(ent).children) {
                pending.emplace_back(child, hidden);
            }
        }
    }
}

auto app::refresh_volume_bounds_() -> void {
    auto& world = get_engine().get_world();

    vw::content::model_resource model;
    const auto it = state_.scene.name_to_entity.find(state_.edited_node());
    if (it != state_.scene.name_to_entity.end() && world.has<ecs::model_component>(it->second)) {
        model = world.system<ecs::model_system>().resource(it->second);
    }

    if (!model) {
        state_.volume.source = vw::content::invalid_model_identity;
        state_.volume.occupied.reset();
        return;
    }

    const auto id = model.identity();
    if (id == state_.volume.source) {
        return;
    }

    state_.volume.source   = id;
    state_.volume.occupied = vw::content::occupied_bounds(model);
}

auto app::render_collider_overlay_() -> void {
    if (!state_.ctx.shows(panels::colliders) || !state_.ui.show_colliders) {
        return;
    }

    auto& world                   = get_engine().get_world();
    auto& renderer                = get_engine().get_renderer();
    const ecs::layer_mask hurtbox = world.resource<ecs::layer_table>().bit("hurtbox");
    const ecs::layer_mask hitbox  = world.resource<ecs::layer_table>().bit("hitbox");
    for (const auto& [name, ent] : state_.scene.name_to_entity) {
        const auto* held   = world.try_get<ecs::collider_component>(ent);
        const auto* placed = world.try_get<ecs::transform_component>(ent);
        if (held == nullptr || placed == nullptr) {
            continue;
        }
        const bool chosen = name == state_.scene.selected_name;
        for (const ecs::collider_box& box : held->boxes) {
            const bool takes = (box.layers & hurtbox) != 0;
            const bool deals = (box.layers & hitbox) != 0;
            const bool solid = (box.layers & ecs::spatial_layer::solid) != 0;
            const color tint = takes && deals ? (chosen ? colors::purple_8 : colors::purple_5) :
                takes                         ? (chosen ? colors::blue_8 : colors::blue_5) :
                deals                         ? (chosen ? colors::red_8 : colors::red_5) :
                solid                         ? (chosen ? colors::green_8 : colors::green_5) :
                                                colors::gray_8;
            renderer.draw_box(
                ecs::world_matrix_of(world, ent) * math::translation_matrix(box.position) *
                    math::rotation_matrix(box.rotation) *
                    math::translation_matrix(box.size * -0.5f),
                box.size,
                tint
            );
        }
    }
}

auto app::render_volume_overlay_() -> void {
    if (!state_.ctx.shows_volume()) {
        return;
    }

    auto& world   = get_engine().get_world();
    const auto it = state_.scene.name_to_entity.find(state_.edited_node());
    if (it == state_.scene.name_to_entity.end()) {
        return;
    }

    const auto ent = it->second;
    if (!world.has<ecs::model_component>(ent) || !world.has<ecs::transform_component>(ent)) {
        return;
    }

    const auto& model_comp = world.get<ecs::model_component>(ent);
    auto& renderer         = get_engine().get_renderer();

    if (state_.volume.occupied) {
        const auto& bounds = *state_.volume.occupied;
        const auto size    = bounds.size();

        const auto corner = vec3f{
            static_cast<float32>(bounds.min.x),
            static_cast<float32>(bounds.min.y),
            static_cast<float32>(bounds.min.z),
        };

        renderer.draw_box(
            ecs::model_matrix(ecs::world_matrix_of(world, ent), model_comp) *
                math::translation_matrix(corner),
            vec3f{
                static_cast<float32>(size.x),
                static_cast<float32>(size.y),
                static_cast<float32>(size.z),
            },
            colors::amber_8
        );
    }

    if (state_.volume.selection && state_.ctx.allows_volume_edit()) {
        const auto& box = state_.volume.selection->box;
        const auto size = box.size();

        const auto corner = vec3f{
            static_cast<float32>(box.min.x),
            static_cast<float32>(box.min.y),
            static_cast<float32>(box.min.z),
        };

        renderer.draw_box(
            ecs::model_matrix(ecs::world_matrix_of(world, ent), model_comp) *
                math::translation_matrix(corner),
            vec3f{
                static_cast<float32>(size.x),
                static_cast<float32>(size.y),
                static_cast<float32>(size.z),
            },
            colors::white
        );
    }

    const auto node       = ecs::world_matrix_of(world, ent);
    constexpr float32 arm = 1.5f;

    renderer.draw_line(node * vec3f{-arm, 0.f, 0.f}, node * vec3f{arm, 0.f, 0.f}, colors::purple_8);
    renderer.draw_line(node * vec3f{0.f, -arm, 0.f}, node * vec3f{0.f, arm, 0.f}, colors::purple_8);
    renderer.draw_line(node * vec3f{0.f, 0.f, -arm}, node * vec3f{0.f, 0.f, arm}, colors::purple_8);
}

auto app::init_asset_dirs_() -> void {
    for (const auto& dir :
         {app_state::prefab_dir(),
          app_state::model_dir(),
          app_state::clip_dir(),
          app_state::fsm_dir()}) {
        if (std::filesystem::exists(dir)) {
            continue;
        }

        std::error_code ec;
        std::filesystem::create_directories(dir, ec);
        if (ec) {
            log::critical(
                "Failed to create asset directory '{}': {}",  //
                dir.string(),
                ec.message()
            );
        }
    }
}

}  // namespace vw::sculptor
