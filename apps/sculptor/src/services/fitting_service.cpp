module vw.sculptor;

import std;

import vw.core;
import vw.world.content;
import vw.world;
import vw.gfx.window;
import vw.gfx;

namespace vw::sculptor {

namespace {

constexpr std::string_view memory_file = "sculptor_fittings.json";

[[nodiscard]] auto refuse(
    std::string message
) -> std::unexpected<std::string> {
    return std::unexpected(std::move(message));
}

[[nodiscard]] auto joined(
    const std::vector<std::string>& names
) -> std::string {
    std::string list;
    for (const std::string& name : names) {
        if (!list.empty()) {
            list += ", ";
        }
        list += name;
    }
    return list.empty() ? std::string{"none"} : list;
}

[[nodiscard]] auto placement_of(
    const ecs::transform_component& placed
) -> ecs::socket_placement {
    return {
        .position = placed.get_position(),
        .rotation = placed.get_rotation(),
        .scale    = placed.get_scale()
    };
}

[[nodiscard]] auto read_memory() -> json::object {
    const auto text = vw::fs::read_text(std::string{memory_file});
    if (!text) {
        return {};
    }
    auto parsed = json::parse(*text);
    if (!parsed || !parsed->is_object()) {
        return {};
    }
    return *parsed->as_object();
}

}  // namespace

fitting_service::fitting_service(
    engine_type& eng, app_state& state, vw::content::model_library& library
)
    : engine_(&eng), state_(&state), library_(&library) {}

// см. docs/tools/sculptor-mcp.md#mcp-в-sculptor
auto fitting_service::sockets_of(
    std::string_view prefab
) const -> std::vector<fitting_point> {
    std::vector<fitting_point> found;
    const auto filename = prefab_filename(prefab);
    if (!filename) {
        return found;
    }
    const auto text = vw::fs::read_text(app_state::prefab_dir() / std::filesystem::path{*filename});
    if (!text) {
        log::warn("{}", text.error().describe());
        return found;
    }
    std::istringstream file{*text};
    std::string node;
    for (std::string line; std::getline(file, line);) {
        if (!line.empty() && line.back() == '\r') {
            line.pop_back();
        }
        std::istringstream words{line};
        std::string keyword;
        std::string name;
        words >> keyword >> name;
        if (keyword == "entity") {
            node = name;
        } else if (keyword == "socket" && !node.empty() && !name.empty()) {
            found.push_back({.node = node, .socket = name});
        }
    }
    return found;
}

auto fitting_service::show(
    std::string_view prefab, std::string_view node, std::string_view socket
) -> outcome {
    auto& scene     = state_->scene;
    const auto root = scene.name_to_entity.find(scene.root_name);
    if (root == scene.name_to_entity.end()) {
        return refuse("there is no thing to fit: the open prefab has no root node yet");
    }

    const auto filename = prefab_filename(prefab);
    if (!filename) {
        return refuse(std::format("'{}' cannot name a prefab file", prefab));
    }
    const std::filesystem::path filepath =
        app_state::prefab_dir() / std::filesystem::path{*filename};
    const auto status = fs::status(filepath);
    if (!status) {
        return refuse(status.error().describe());
    }
    if (status->type() != std::filesystem::file_type::regular) {
        return refuse(
            std::format(
                "there is no prefab '{}'; assets_list names the prefabs there are", *filename
            )
        );
    }

    auto& world = engine_->get_world();
    state_->fitting.clear(world);

    vw::content::vox_parser_plain parser;
    ecs::vox_deserializer deserializer{world, parser, *library_};
    const ecs::vox_deserializer::options opts{
        .skip_tags = {"anim_target"}, .models = ecs::model_instance_mode::static_instance
    };
    auto loaded = deserializer.deserialize(filepath, opts);
    if (!loaded.has_value()) {
        return refuse(std::format("the prefab '{}' does not load", *filename));
    }

    const auto drop = [&](std::string message) -> outcome {
        destroy_editor_entities(world, loaded->entities);
        return refuse(std::move(message));
    };

    const auto host_root = loaded->name_to_entity.find(loaded->root_name);
    const auto holder    = loaded->name_to_entity.find(std::string{node});
    if (host_root == loaded->name_to_entity.end() || holder == loaded->name_to_entity.end()) {
        std::vector<std::string> names;
        for (const auto& name : loaded->name_to_entity | std::views::keys) {
            names.push_back(name);
        }
        std::ranges::sort(names);
        return drop(
            std::format("'{}' has no node '{}'; its nodes are: {}", *filename, node, joined(names))
        );
    }

    const ecs::socket_point* point = world.has<ecs::socket_component>(holder->second) ?
        world.get<ecs::socket_component>(holder->second).find(std::string{socket}) :
        nullptr;
    if (point == nullptr) {
        std::vector<std::string> names;
        if (world.has<ecs::socket_component>(holder->second)) {
            for (const ecs::socket_point& one :
                 world.get<ecs::socket_component>(holder->second).sockets) {
                names.push_back(one.name);
            }
        }
        return drop(
            std::format(
                "the node '{}' has no socket '{}'; its sockets are: {}", node, socket, joined(names)
            )
        );
    }

    ecs::socket_placement to_socket{
        .position = point->position, .rotation = point->rotation, .scale = point->scale
    };
    for (ecs::entity at = holder->second; at != host_root->second && at.is_valid();) {
        to_socket = ecs::compose_placements(
            placement_of(world.get<ecs::transform_component>(at)), to_socket
        );
        const auto& links = world.get<ecs::hierarchy_component>(at);
        at                = links.has_parent() ? links.parent : ecs::invalid_entity;
    }
    const ecs::socket_placement host_at = ecs::invert_placement(to_socket);
    world.edit<ecs::transform_component>(host_root->second).set_position(host_at.position);
    world.edit<ecs::transform_component>(host_root->second).set_rotation(host_at.rotation);
    world.edit<ecs::transform_component>(host_root->second).set_scale(host_at.scale);

    auto& variants = world.system<ecs::variant_system>();
    for (const ecs::entity ent : loaded->entities) {
        variants.mark_content(ent, root->second);
    }

    fitting_state& shown = state_->fitting;
    shown.prefab         = *filename;
    shown.node           = std::string{node};
    shown.socket         = std::string{socket};
    shown.root           = loaded->root_name;
    shown.entities       = std::move(loaded->entities);
    shown.parts          = std::move(loaded->name_to_entity);
    shown.names          = std::move(loaded->entity_to_name);
    shown.fitted_to      = state_->file.filename;
    std::erase_if(shown.hidden_parts, [&](const std::string& name) {
        return !shown.parts.contains(name);
    });
    apply_visibility_();
    remember_();
    return {};
}

auto fitting_service::hide() -> void {
    state_->fitting.clear(engine_->get_world());
    state_->fitting.hidden_parts.clear();
    state_->fitting.fitted_to = state_->file.filename;
    remember_();
}

auto fitting_service::set_visible(
    bool visible
) -> void {
    state_->fitting.visible = visible;
    apply_visibility_();
}

auto fitting_service::set_hidden_parts(
    const std::vector<std::string>& parts
) -> outcome {
    fitting_state& shown = state_->fitting;
    for (const std::string& name : parts) {
        if (!shown.parts.contains(name)) {
            return refuse(
                std::format(
                    "the body has no part '{}'; its parts are: {}", name, joined(part_names())
                )
            );
        }
    }
    shown.hidden_parts = std::unordered_set<std::string>{parts.begin(), parts.end()};
    apply_visibility_();
    return {};
}

auto fitting_service::part_names() const -> std::vector<std::string> {
    std::vector<std::string> names;
    for (const auto& name : state_->fitting.parts | std::views::keys) {
        names.push_back(name);
    }
    std::ranges::sort(names);
    return names;
}

auto fitting_service::show_only_fitted_part() -> void {
    auto& world          = engine_->get_world();
    fitting_state& shown = state_->fitting;
    const auto fitted    = shown.parts.find(shown.node);
    if (fitted == shown.parts.end()) {
        return;
    }

    std::unordered_set<std::string> kept;
    for (ecs::entity at = fitted->second; at.is_valid();) {
        if (const auto named = shown.names.find(at); named != shown.names.end()) {
            kept.insert(named->second);
        }
        const auto& links = world.get<ecs::hierarchy_component>(at);
        at                = links.has_parent() ? links.parent : ecs::invalid_entity;
    }
    std::vector<ecs::entity> below{fitted->second};
    while (!below.empty()) {
        const ecs::entity at = below.back();
        below.pop_back();
        if (const auto named = shown.names.find(at); named != shown.names.end()) {
            kept.insert(named->second);
        }
        for (const ecs::entity child : world.get<ecs::hierarchy_component>(at).children) {
            below.push_back(child);
        }
    }

    shown.hidden_parts.clear();
    for (const auto& name : shown.parts | std::views::keys) {
        if (!kept.contains(name)) {
            shown.hidden_parts.insert(name);
        }
    }
    apply_visibility_();
}

auto fitting_service::apply_visibility_() -> void {
    auto& world          = engine_->get_world();
    fitting_state& shown = state_->fitting;
    const auto root      = shown.parts.find(shown.root);
    if (root == shown.parts.end()) {
        return;
    }

    std::vector<std::pair<ecs::entity, bool>> pending{{root->second, !shown.visible}};
    while (!pending.empty()) {
        const auto [ent, inherited] = pending.back();
        pending.pop_back();

        const auto named = shown.names.find(ent);
        const bool hidden =
            inherited || (named != shown.names.end() && shown.hidden_parts.contains(named->second));
        if (world.has<ecs::model_component>(ent) &&
            world.get<ecs::model_component>(ent).visible == hidden) {
            world.edit<ecs::model_component>(ent).visible = !hidden;
        }
        if (world.has<ecs::hierarchy_component>(ent)) {
            for (const ecs::entity child : world.get<ecs::hierarchy_component>(ent).children) {
                pending.emplace_back(child, hidden);
            }
        }
    }
}

// см. docs/tools/sculptor-mcp.md#mcp-в-sculptor
auto fitting_service::follow_document() -> void {
    fitting_state& shown = state_->fitting;
    if (shown.fitted_to == state_->file.filename) {
        return;
    }
    shown.clear(engine_->get_world());
    shown.hidden_parts.clear();
    shown.visible   = true;
    shown.fitted_to = state_->file.filename;
    if (state_->file.filename.empty() ||
        !state_->scene.name_to_entity.contains(state_->scene.root_name)) {
        return;
    }

    const json::object memory = read_memory();
    const json::value* held   = memory.find(state_->file.filename);
    if (held == nullptr || !held->is_object()) {
        return;
    }
    const json::object& entry = *held->as_object();
    const auto text           = [&](std::string_view key) -> std::string {
        const json::value* found = entry.find(key);
        return found != nullptr && found->is_string() ? *found->as_string() : std::string{};
    };
    const std::string prefab = text("prefab");
    if (!prefab.empty()) {
        static_cast<void>(show(prefab, text("node"), text("socket")));
    }
}

auto fitting_service::remember_() const -> void {
    if (state_->file.filename.empty()) {
        return;
    }
    json::object memory        = read_memory();
    const fitting_state& shown = state_->fitting;
    if (shown.is_shown()) {
        memory.set(
            state_->file.filename,
            json::object{{"prefab", shown.prefab}, {"node", shown.node}, {"socket", shown.socket}}
        );
    } else {
        memory.erase(state_->file.filename);
    }
    const auto written = vw::fs::write_text(
        std::filesystem::path{memory_file},
        json::dump(json::value{std::move(memory)}),
        vw::fs::write_mode::replace
    );
    if (!written) {
        log::warn("{}", written.error().describe());
    }
}

}  // namespace vw::sculptor
