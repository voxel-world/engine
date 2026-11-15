module vw.sculptor;

import std;

import vw.core;
import vw.world.content;
import vw.world;
import vw.gfx.window;
import vw.gfx;

namespace vw::sculptor {

auto destroy_editor_entities(
    world_type& world, std::span<const ecs::entity> roots
) -> void {
    struct visit {
        ecs::entity ent;
        bool children_done = false;
    };
    std::vector<visit> pending;
    pending.reserve(roots.size());
    for (const auto ent : roots) {
        pending.push_back({ent, false});
    }
    std::vector<uint64> visited;
    while (!pending.empty()) {
        const auto current = pending.back();
        pending.pop_back();
        if (!world.registry().alive(current.ent)) {
            continue;
        }
        if (current.children_done) {
            world.destroy(current.ent);
            continue;
        }
        if (current.ent.index >= visited.size()) {
            visited.resize(static_cast<std::size_t>(current.ent.index) + 1, 0);
        }
        const auto generation_stamp = static_cast<uint64>(current.ent.generation) + 1;
        if (visited[current.ent.index] == generation_stamp) {
            continue;
        }
        visited[current.ent.index] = generation_stamp;
        pending.push_back({current.ent, true});
        if (const auto* hierarchy = world.try_get<ecs::hierarchy_component>(current.ent)) {
            for (const auto child : hierarchy->children) {
                pending.push_back({child, false});
            }
        }
        if (const auto* slot = world.try_get<ecs::variant_slot_component>(current.ent)) {
            for (const auto content : slot->content) {
                pending.push_back({content, false});
            }
        }
    }
}

auto scene_state::clear_entities(
    world_type& world
) -> void {
    destroy_editor_entities(world, entities);
    entities.clear();
    name_to_entity.clear();
    entity_to_name.clear();
}

auto socket_state::socket_preview::destroy_entities(
    world_type& world
) -> void {
    destroy_editor_entities(world, entities);
    entities.clear();
}

auto socket_state::erase_preview(
    const std::string& key, world_type& world
) -> void {
    const auto it = socket_previews.find(key);
    if (it == socket_previews.end()) {
        return;
    }
    it->second.destroy_entities(world);
    socket_previews.erase(it);
}

auto socket_state::erase_previews_for(
    const std::string& entity_name, world_type& world
) -> void {
    const auto prefix = entity_name + ":";
    std::erase_if(socket_previews, [&](auto& kv) {
        if (kv.first.starts_with(prefix)) {
            kv.second.destroy_entities(world);
            return true;
        }
        return false;
    });
}

auto socket_state::rename_previews_for(
    const std::string& entity_name, const std::string& new_name
) -> void {
    const auto prefix = entity_name + ":";

    std::vector<std::string> keys;
    for (const auto& key : socket_previews | std::views::keys) {
        if (key.starts_with(prefix)) {
            keys.push_back(key);
        }
    }

    for (const std::string& key : keys) {
        auto preview  = socket_previews.extract(key);
        preview.key() = socket_preview_key(new_name, key.substr(prefix.size()));
        socket_previews.insert(std::move(preview));
    }
}

auto socket_state::clear_all(
    world_type& world
) -> void {
    for (auto& preview : socket_previews | std::views::values) {
        preview.destroy_entities(world);
    }
    socket_previews.clear();
}

auto app_state::reset(
    world_type& world
) -> void {
    if (paste.preview.is_valid() && world.registry().alive(paste.preview)) {
        destroy_editor_entities(world, std::array{paste.preview});
    }
    scene.clear_entities(world);
    sockets.clear_all(world);
    fitting.clear(world);

    auto kept_clipboard                = std::move(clipboard);
    auto kept_mcp                      = std::move(mcp);
    const bool kept_startup_modal_open = ui.startup_modal_open;

    *this                 = app_state{};
    clipboard             = std::move(kept_clipboard);
    mcp                   = std::move(kept_mcp);
    ui.startup_modal_open = kept_startup_modal_open;
}

auto animation_state::has_unsaved_clip(
    const std::string& name
) const -> bool {
    const auto it = unsaved_clips.find(name);
    return it != unsaved_clips.end() && it->second;
}

auto animation_state::has_any_unsaved_clip() const -> bool {
    return std::ranges::any_of(unsaved_clips | std::views::values, [](bool v) { return v; });
}

auto animation_state::get_layer_for_clip(
    const std::string& name
) const -> std::size_t {
    const auto it = clip_to_layer.find(name);
    return it != clip_to_layer.end() ? it->second : 0;
}

auto animation_state::get_clip_settings(
    const std::string& name
) const -> clip_settings {
    const auto it = clip_settings_map.find(name);
    return it != clip_settings_map.end() ? it->second : clip_settings{};
}

auto animation_state::get_clip_settings_mut(
    const std::string& name
) -> clip_settings& {
    return clip_settings_map[name];
}

auto app_state::prefab_dir() -> std::filesystem::path {
    return std::filesystem::path{asset_root_name} / vw::content::dirs::prefabs;
}

auto app_state::model_dir() -> std::filesystem::path {
    return std::filesystem::path{asset_root_name} / vw::content::dirs::models;
}

auto app_state::clip_dir() -> std::filesystem::path {
    return std::filesystem::path{asset_root_name} / vw::content::dirs::animations;
}

auto app_state::fsm_dir() -> std::filesystem::path {
    return std::filesystem::path{asset_root_name} / vw::content::dirs::fsm;
}

}  // namespace vw::sculptor
