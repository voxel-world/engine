module vw.sculptor;

import std;

import vw.core;
import vw.world.content;
import vw.world;
import vw.gfx.window;
import vw.gfx;

namespace vw::sculptor {

namespace {

[[nodiscard]] auto collect_subtree(
    ecs::world& world, ecs::entity top
) -> std::vector<ecs::entity> {
    std::vector<ecs::entity> found{top};

    for (std::size_t at = 0; at < found.size(); ++at) {
        const ecs::entity ent = found[at];
        if (!world.has<ecs::hierarchy_component>(ent)) {
            continue;
        }

        const std::vector<ecs::entity> children = world.get<ecs::hierarchy_component>(ent).children;
        found.insert(found.end(), children.begin(), children.end());
    }

    return found;
}

}  // namespace

delete_entity_operation::delete_entity_operation(
    engine_type& engine,
    app_state& state,
    vw::content::model_library& library,
    const delete_entity_params& params
)
    : engine_(&engine), state_(&state), library_(&library), params_(params) {}

auto delete_entity_operation::execute() -> void {
    auto& scene = state_->scene;

    const auto node = scene.name_to_entity.find(params_.name);
    if (node == scene.name_to_entity.end()) {
        return;
    }

    auto& world           = engine_->get_world();
    const ecs::entity top = node->second;

    parent_name_.clear();
    index_among_siblings_ = 0;

    const ecs::entity parent = world.get<ecs::hierarchy_component>(top).parent;
    if (parent.is_valid()) {
        if (const auto named = scene.entity_to_name.find(parent);
            named != scene.entity_to_name.end()) {
            parent_name_ = named->second;
        }

        const auto& siblings  = world.get<ecs::hierarchy_component>(parent).children;
        index_among_siblings_ = static_cast<std::size_t>(
            std::distance(siblings.begin(), std::ranges::find(siblings, top))
        );
    }

    was_root_ = scene.root_name == params_.name;

    vw::content::vox_writer_plain writer;
    snapshot_ =
        ecs::vox_serializer{world, writer, top, {.entity_names = scene.entity_to_name}}.extract();

    saved_nodes_.clear();
    for (const vw::content::vox_entity_data& data : snapshot_.entities) {
        const ecs::entity ent = scene.name_to_entity.at(data.name);

        saved_node saved{
            .name       = data.name,
            .placement  = world.get<ecs::transform_component>(ent),
            .volume     = {},
            .source     = {},
            .original   = ent,
            .candidates = {},
        };

        if (world.has<ecs::model_component>(ent)) {
            const auto& model_comp = world.get<ecs::model_component>(ent);
            if (model_comp.has_model()) {
                saved.volume = capture_volume(*engine_, ent);
                saved.source = model_comp.source;
            }
        }

        auto& candidates = state_->file.candidate_versions;
        for (auto candidate = candidates.begin(); candidate != candidates.end();) {
            if (candidate->node == ent) {
                saved.candidates.push_back(std::move(*candidate));
                candidate = candidates.erase(candidate);
            } else {
                ++candidate;
            }
        }
        saved_nodes_.push_back(std::move(saved));
    }

    for (const saved_node& saved : saved_nodes_) {
        const ecs::entity ent = scene.name_to_entity.at(saved.name);

        state_->sockets.erase_previews_for(saved.name, world);
        scene.hidden_nodes.erase(saved.name);
        scene.entity_to_name.erase(ent);
        scene.name_to_entity.erase(saved.name);
        std::erase(scene.entities, ent);
    }

    destroy_editor_entities(world, std::array{top});

    if (was_root_) {
        scene.root_name.clear();
    }
    scene.selected_name = parent_name_;

    state_->file.has_unsaved_changes = true;
}

auto delete_entity_operation::undo() -> void {
    if (saved_nodes_.empty()) {
        return;
    }

    auto& scene = state_->scene;
    auto& world = engine_->get_world();

    vw::content::vox_parser_plain parser;
    ecs::vox_deserializer deserializer{world, parser, *library_};
    auto restored = deserializer.instantiate(snapshot_, {});

    for (saved_node& saved : saved_nodes_) {
        const auto found = restored.name_to_entity.find(saved.name);
        if (found == restored.name_to_entity.end()) {
            continue;
        }
        const ecs::entity ent = found->second;

        world.edit<ecs::transform_component>(ent) = saved.placement;
        if (world.has<ecs::animation_target_component>(ent)) {
            world.edit<ecs::animation_target_component>(ent).rest = saved.placement;
        }

        if (const auto* slot = world.try_get<ecs::variant_slot_component>(ent); slot != nullptr &&
            slot->selected < slot->candidates.size() &&
            slot->candidates[slot->selected].extension() == ".vox") {
            static_cast<void>(
                select_document_variant(*engine_, *state_, *library_, ent, slot->selected)
            );
        }

        if (saved.volume.valid()) {
            static_cast<void>(
                world.system<ecs::model_system>().restore(ent, saved.volume, saved.source)
            );
        }
        for (auto& candidate : saved.candidates) {
            candidate.node = ent;
            state_->file.candidate_versions.push_back(std::move(candidate));
        }
        saved.candidates.clear();
    }

    const auto top    = restored.name_to_entity.find(params_.name);
    const auto parent = scene.name_to_entity.find(parent_name_);
    if (top != restored.name_to_entity.end() && parent != scene.name_to_entity.end()) {
        world.system<ecs::hierarchy_system>().set_parent(
            top->second, parent->second, index_among_siblings_
        );
    }

    for (const auto& [name, ent] : restored.name_to_entity) {
        scene.name_to_entity[name] = ent;
        scene.entity_to_name[ent]  = name;
        scene.entities.push_back(ent);
    }

    if (was_root_) {
        scene.root_name = params_.name;
    }
    scene.selected_name = params_.name;

    state_->file.has_unsaved_changes = true;
}

}  // namespace vw::sculptor
