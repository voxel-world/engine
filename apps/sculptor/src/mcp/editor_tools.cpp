module vw.sculptor;

import std;

import vw.core;
import vw.world.content;
import vw.world;
import vw.gfx;

namespace vw::sculptor::mcp {

namespace {

constexpr std::string_view delete_schema = R"({
    "type": "object",
    "properties": {
        "kind": {"enum": ["prefab", "clip", "machine"], "description": "What the file is."},
        "name": {"type": "string", "description": "File name in its folder, with or without the extension."}
    },
    "required": ["kind", "name"],
    "additionalProperties": false
})";

constexpr std::string_view no_arguments =
    R"({"type": "object", "properties": {}, "additionalProperties": false})";

[[nodiscard]] auto name_of(
    edit_kind kind
) -> std::string_view {
    switch (kind) {
        case edit_kind::prefab:
            return "prefab";
        case edit_kind::model:
            return "volume";
        case edit_kind::clip:
            return "clip";
        case edit_kind::fsm:
            return "machine";
        case edit_kind::paste:
            return "paste";
    }
    return "unknown";
}

[[nodiscard]] auto name_of(
    tools tool
) -> std::string_view {
    switch (tool) {
        case tools::invalid:
            return "none";
        case tools::select_entity:
            return "select_node";
        case tools::add_voxel:
            return "add_voxel";
        case tools::remove_voxel:
            return "remove_voxel";
        case tools::paint_voxel:
            return "paint_voxel";
        case tools::material_brush:
            return "material_brush";
        case tools::color_picker:
            return "color_picker";
        case tools::move_pivot:
            return "move_pivot";
        case tools::select_box:
            return "select_box";
        case tools::place_paste:
            return "place_paste";
        case tools::pose:
            return "pose";
    }
    return "unknown";
}

[[nodiscard]] auto describe_editor(
    const editor_bindings& bindings
) -> json::value {
    const app_state& state = *bindings.state;

    json::array contexts;
    for (const edit_context& context : state.ctx.stack) {
        json::object entry{{"kind", name_of(context.kind)}};
        if (!context.node_name.empty()) {
            entry.set("node", context.node_name);
        }
        if (context.kind == edit_kind::fsm) {
            entry.set("layer", context.layer);
        }
        contexts.emplace_back(std::move(entry));
    }

    std::vector<std::string_view> unsaved_clip_names;
    for (const auto& [clip_name, unsaved] : state.anim.unsaved_clips) {
        if (unsaved) {
            unsaved_clip_names.emplace_back(clip_name);
        }
    }
    std::ranges::sort(unsaved_clip_names);

    json::array unsaved_clips;
    for (const std::string_view clip_name : unsaved_clip_names) {
        unsaved_clips.emplace_back(clip_name);
    }

    json::array open_clips;
    for (std::string& clip_name : bindings.clips->open_clips()) {
        open_clips.emplace_back(std::move(clip_name));
    }

    auto& world        = bindings.engine->get_world();
    uint64 model_count = 0;
    world.registry().for_each<ecs::model_component>(
        [&](ecs::entity, const ecs::model_component& model) {
            if (model.has_model()) {
                ++model_count;
            }
        }
    );
    const auto mesh_jobs = bindings.engine->get_renderer().get_mesh_pool().get_task_stats();
    return json::object{
        {"world_entity_count", static_cast<uint64>(world.registry().alive_entities().size())},
        {"world_model_count", model_count},
        {"mesh_pending_count", bindings.engine->get_renderer().get_mesh_pool().get_pending_count()},
        {"mesh_jobs_queued", mesh_jobs.queued},
        {"mesh_jobs_running", mesh_jobs.running},
        {"prefab", json_or_null(state.file.filename)},
        {"asset_root", app_state::asset_root_name},
        {"root_node", json_or_null(state.scene.root_name)},
        {"node_count", state.scene.name_to_entity.size()},
        {"selected_node", json_or_null(state.scene.selected_name)},
        {"edited_node", json_or_null(state.edited_node())},
        {"context", name_of(state.ctx.kind())},
        {"context_stack", std::move(contexts)},
        {"tool", name_of(state.tool.selected_tool)},
        {"clip", json_or_null(state.anim.selected_clip_name)},
        {"open_clips", std::move(open_clips)},
        {"machine", state.fsm.is_open() ? json::value{state.fsm.source.str()} : json::value{}},
        {"fitting",
         state.fitting.is_shown() ?
             json::value{json::object{
                 {"prefab", state.fitting.prefab},
                 {"node", state.fitting.node},
                 {"socket", state.fitting.socket},
                 {"visible", state.fitting.visible},
             }} :
             json::value{}},
        {"unsaved",
         json::object{
             {"prefab", state.file.has_unsaved_changes},
             {"machine", state.fsm.has_unsaved_changes},
             {"clips", std::move(unsaved_clips)},
         }},
        {"can_undo", !bindings.operations->is_undo_empty()},
        {"can_redo", !bindings.operations->is_redo_empty()},
        {"window_visible", bindings.engine->get_renderer().has_drawable_surface()},
        {"busy", json_or_null(editor_busy_reason(state))},
    };
}

[[nodiscard]] auto history_state(
    const editor_bindings& bindings
) -> json::value {
    return json::object{
        {"can_undo", !bindings.operations->is_undo_empty()},
        {"can_redo", !bindings.operations->is_redo_empty()},
        {"context", name_of(bindings.state->ctx.kind())},
    };
}

[[nodiscard]] auto list_refs(
    const std::filesystem::path& dir, std::string_view extension
) -> json::value {
    std::vector<std::string> refs;
    for (const vw::content::asset_ref& ref : collect_asset_refs(dir, extension)) {
        refs.push_back(ref.str());
    }
    std::ranges::sort(refs);

    json::array listed;
    listed.reserve(refs.size());
    for (std::string& ref : refs) {
        listed.emplace_back(std::move(ref));
    }
    return listed;
}

[[nodiscard]] auto list_assets() -> json::value {
    json::array prefabs;
    for (std::string& filename : list_prefabs()) {
        prefabs.emplace_back(std::move(filename));
    }

    return json::object{
        {"prefabs", std::move(prefabs)},
        {"volumes", list_refs(app_state::model_dir(), ".voxm")},
        {"clips", list_refs(app_state::clip_dir(), ".voxa")},
        {"machines", list_refs(app_state::fsm_dir(), ".voxf")},
    };
}

[[nodiscard]] auto list_materials(
    const voxel_catalog& catalog
) -> json::value {
    const auto rows = catalog.materials.all();

    json::array listed;
    for (const material_def& row : rows) {
        if (!catalog.materials.known(row.id)) {
            continue;
        }
        listed.emplace_back(
            json::object{
                {"index", row.id.value},
                {"name", row.name},
                {"glow", row.glow},
                {"light_range", row.light_range},
                {"sways", row.sways},
            }
        );
    }
    return json::object{{"materials", std::move(listed)}};
}

[[nodiscard]] auto list_palette(
    const voxel_catalog& registry
) -> json::value {
    json::array voxels;
    for (const color_def& type : registry.colors.all()) {
        if (type.id.value == 0 || !registry.colors.known(type.id)) {
            continue;
        }

        const color tint = type.value;
        json::object entry{
            {"index", type.id.value},
            {"name", type.name},
            {"color", std::format("#{:02x}{:02x}{:02x}", tint.r(), tint.g(), tint.b())},
        };
        voxels.emplace_back(std::move(entry));
    }

    json::array groups;
    for (const color_group& group : registry.colors.groups()) {
        groups.emplace_back(
            json::object{
                {"name", group.name},
                {"first_index", group.first.value},
                {"count", group.count},
            }
        );
    }

    return json::object{
        {"air_index", 0},
        {"voxels", std::move(voxels)},
        {"groups", std::move(groups)},
    };
}

}  // namespace

auto json_of(
    float32 number
) -> json::value {
    if (number == 0.0F) {
        return 0.0;
    }

    std::array<char, 32> digits{};
    const auto written = std::to_chars(digits.data(), digits.data() + digits.size(), number);

    float64 shortest = 0.0;
    std::from_chars(digits.data(), written.ptr, shortest);
    return shortest;
}

auto json_of(
    const vec3f& vector
) -> json::value {
    return json::array{json_of(vector.x), json_of(vector.y), json_of(vector.z)};
}

auto json_of(
    const vec3i& vector
) -> json::value {
    return json::array{vector.x, vector.y, vector.z};
}

auto json_or_null(
    std::string_view text
) -> json::value {
    return text.empty() ? json::value{} : json::value{text};
}

auto editor_busy_reason(
    const app_state& state
) -> std::string_view {
    if (state.paste.active()) {
        return "a paste is being placed; confirm or cancel it in the editor";
    }
    return state.activity.busy_reason;
}

auto when_idle(
    const editor_bindings& bindings, tool_body body
) -> tool_body {
    return [bindings, body = std::move(body)](const json::value& arguments) -> tool_outcome {
        const std::string_view reason = editor_busy_reason(*bindings.state);
        if (!reason.empty()) {
            return tool_failure(std::format("the editor is busy: {}", reason));
        }
        return body(arguments);
    };
}

auto make_editor_tools(
    const editor_bindings& bindings
) -> std::vector<tool> {
    std::vector<tool> tools;

    tools.push_back(
        tool{
            .name = "editor_state",
            .description =
                "Report what the editor has open: the prefab, the edit context, the selected and "
                "edited node, the active clip and state machine, unsaved changes, whether undo and "
                "redo are possible, and whether the editor is busy. Call this first and after "
                "anything fails.",
            .input_schema = no_arguments,
            .run          = [bindings](const json::value&) -> tool_outcome {
                return tool_success(describe_editor(bindings));
            },
        }
    );

    tools.push_back(
        tool{
            .name = "assets_list",
            .description =
                "List the asset files the editor can open, as paths relative to the asset root: "
                "prefabs (.vox, by file name), volumes (.voxm), animation clips (.voxa) and state "
                "machines (.voxf).",
            .input_schema = no_arguments,
            .run = [](const json::value&) -> tool_outcome { return tool_success(list_assets()); },
        }
    );

    tools.push_back(
        tool{
            .name = "asset_delete",
            .description =
                "Delete an asset file from disk: a prefab together with the folder of its volumes, "
                "an animation clip, or a state machine. It cannot be undone from the editor; only "
                "version control brings a file back. Refused while the asset is open or while "
                "another asset names it, and the answer says which.",
            .input_schema = delete_schema,
            .run = when_idle(bindings, [bindings](const json::value& arguments) -> tool_outcome {
                argument_reader in{arguments};
                in.allow({"kind", "name"});
                const std::string kind = in.text("kind");
                const std::string name = in.text("name");
                if (in.failed()) {
                    return tool_failure(in.error());
                }

                asset_kind wanted = asset_kind::prefab;
                if (kind == "clip") {
                    wanted = asset_kind::clip;
                } else if (kind == "machine") {
                    wanted = asset_kind::machine;
                } else if (kind != "prefab") {
                    return tool_failure(
                        std::format(
                            "arguments.kind: expected prefab, clip or machine, found '{}'", kind
                        )
                    );
                }

                const auto removed = bindings.assets->remove(wanted, name);
                if (!removed) {
                    return tool_failure(removed.error());
                }

                json::array files;
                for (const std::string& file : *removed) {
                    files.emplace_back(file);
                }
                return tool_success(json::object{{"deleted", std::move(files)}});
            }),
        }
    );

    tools.push_back(
        tool{
            .name = "palette_list",
            .description =
                "List every voxel a volume may contain: its index, name and colour. "
                "Index 0 is air. "
                "The palette is fixed and shared by all volumes.",
            .input_schema = no_arguments,
            .run          = [bindings](const json::value&) -> tool_outcome {
                return tool_success(list_palette(bindings.engine->get_catalog()));
            },
        }
    );

    tools.push_back(
        tool{
            .name = "material_list",
            .description =
                "List the materials a voxel may be made of: index, name and what the material "
                "does. "
                "'glow' is how far a soft shine spreads past the voxel in sixteenths of a world "
                "voxel (0-16, a quarter of that on models), 'light_range' how many "
                "voxels its light reaches around it (0-16), 'sways' whether it moves in the wind. "
                "A voxel "
                "is a colour from palette_list plus one of these; 'inert' does nothing.",
            .input_schema = no_arguments,
            .run          = [bindings](const json::value&) -> tool_outcome {
                return tool_success(list_materials(bindings.engine->get_catalog()));
            },
        }
    );

    tools.push_back(
        tool{
            .name = "undo",
            .description =
                "Undo the last edit, exactly as Ctrl+Z in the editor. The history is shared with "
                "the "
                "user and is cleared by opening, closing, creating or renaming a prefab.",
            .input_schema = no_arguments,
            .run          = when_idle(bindings, [bindings](const json::value&) -> tool_outcome {
                if (bindings.operations->is_undo_empty()) {
                    return tool_failure("there is nothing to undo");
                }
                bindings.operations->undo();
                return tool_success(history_state(bindings));
            }),
        }
    );

    tools.push_back(
        tool{
            .name = "redo",
            .description =
                "Redo the edit that undo took back, exactly as Ctrl+Shift+Z in the editor.",
            .input_schema = no_arguments,
            .run          = when_idle(bindings, [bindings](const json::value&) -> tool_outcome {
                if (bindings.operations->is_redo_empty()) {
                    return tool_failure("there is nothing to redo");
                }
                bindings.operations->redo();
                return tool_success(history_state(bindings));
            }),
        }
    );

    append_prefab_tools(tools, bindings);
    append_node_tools(tools, bindings);
    append_volume_tools(tools, bindings);
    append_view_tools(tools, bindings);
    append_clip_tools(tools, bindings);
    append_fsm_tools(tools, bindings);

    return tools;
}

}  // namespace vw::sculptor::mcp
