module vw.sculptor;

import std;
import vw.core;
import vw.world.content;
import vw.world;
import vw.gfx;

namespace vw::sculptor {

auto capture_volume(
    gfx::engine& engine, ecs::entity node
) -> vw::content::model_read_lease {
    auto captured = engine.get_world().system<ecs::model_system>().capture(node);
    return captured ? std::move(*captured) : vw::content::model_read_lease{};
}

auto replace_volume(
    gfx::engine& engine, ecs::entity node, const vw::content::model_resource& next
) -> bool {
    return next &&
        engine.get_world()
            .system<ecs::model_system>()
            .replace_content(node, next.read())
            .has_value();
}

auto restore_volume(
    gfx::engine& engine, ecs::entity node, const vw::content::model_read_lease& version
) -> bool {
    return version.valid() &&
        engine.get_world().system<ecs::model_system>().restore(node, version).has_value();
}

auto remember_candidate(
    gfx::engine& engine, app_state& state, ecs::entity node
) -> void {
    auto& world         = engine.get_world();
    const auto* current = world.try_get<ecs::model_component>(node);
    if (current == nullptr || !current->has_model() ||
        !world.has<ecs::variant_slot_component>(node)) {
        return;
    }
    auto source = current->source;
    if (source.empty()) {
        const auto* slot = world.try_get<ecs::variant_slot_component>(node);
        if (slot != nullptr && slot->selected < slot->candidates.size()) {
            source = slot->candidates[slot->selected];
        }
    }
    if (source.empty()) {
        return;
    }
    auto version = capture_volume(engine, node);
    if (!version.valid()) {
        return;
    }
    auto& versions  = state.file.candidate_versions;
    const auto held = std::ranges::find_if(versions, [&](const candidate_version& item) {
        return item.node == node && item.source == source;
    });
    if (held == versions.end()) {
        versions.push_back({node, source, std::move(version), {}});
    } else {
        held->version = std::move(version);
    }
}

auto select_document_variant(
    gfx::engine& engine,
    app_state& state,
    vw::content::model_library& library,
    ecs::entity node,
    std::size_t index,
    bool resolve_aliases
) -> bool {
    auto& world      = engine.get_world();
    const auto* slot = world.try_get<ecs::variant_slot_component>(node);
    if (slot == nullptr || index >= slot->candidates.size()) {
        return false;
    }
    const auto wanted       = slot->candidates[index];
    auto& versions          = state.file.candidate_versions;
    const auto find_version = [&](const vw::content::asset_ref& source) {
        const auto exact = std::ranges::find_if(versions, [&](const candidate_version& item) {
            return item.node == node && item.source == source;
        });
        if (exact != versions.end() || !resolve_aliases) {
            return exact;
        }
        return std::ranges::find_if(versions, [&](const candidate_version& item) {
            return item.node == node && std::ranges::contains(item.aliases, source);
        });
    };
    const auto retained  = find_version(wanted);
    const auto effective = retained != versions.end() ? retained->source : wanted;
    const auto* current  = world.try_get<ecs::model_component>(node);
    if (current != nullptr && current->source == effective && current->has_model()) {
        auto& selected             = world.edit<ecs::variant_slot_component>(node);
        selected.candidates[index] = effective;
        selected.selected          = index;
        return true;
    }
    remember_candidate(engine, state, node);
    world.edit<ecs::variant_slot_component>(node).candidates[index] = effective;
    vw::content::vox_parser_plain parser;
    ecs::vox_deserializer deserializer{world, parser, library};
    if (!deserializer.put_variant(node, index, ecs::model_instance_mode::editable_instance)) {
        world.edit<ecs::variant_slot_component>(node).candidates[index] = wanted;
        return false;
    }
    const auto held = find_version(effective);
    if (held != versions.end()) {
        world.edit<ecs::variant_slot_component>(node).candidates[index] = held->source;
        return world.system<ecs::model_system>()
            .restore(node, held->version, held->source)
            .has_value();
    }
    return true;
}

}  // namespace vw::sculptor
