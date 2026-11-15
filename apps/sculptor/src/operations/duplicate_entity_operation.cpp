module vw.sculptor;

import std;

import vw.core;
import vw.world.content;
import vw.world;
import vw.gfx.window;
import vw.gfx;

namespace vw::sculptor {

namespace {

constexpr std::string_view volume_tag = "model";
constexpr std::string_view target_tag = "anim_target";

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

[[nodiscard]] auto mirrored(
    const vec3f& position, vw::content::voxel_axis across
) -> vec3f {
    switch (across) {
        case vw::content::voxel_axis::x:
            return vec3f{-position.x, position.y, position.z};
        case vw::content::voxel_axis::y:
            return vec3f{position.x, -position.y, position.z};
        case vw::content::voxel_axis::z:
            return vec3f{position.x, position.y, -position.z};
    }
    return position;
}

[[nodiscard]] auto mirrored(
    const quat& rotation, vw::content::voxel_axis across
) -> quat {
    switch (across) {
        case vw::content::voxel_axis::x:
            return quat{rotation.x, -rotation.y, -rotation.z, rotation.w};
        case vw::content::voxel_axis::y:
            return quat{-rotation.x, rotation.y, -rotation.z, rotation.w};
        case vw::content::voxel_axis::z:
            return quat{-rotation.x, -rotation.y, rotation.z, rotation.w};
    }
    return rotation;
}

[[nodiscard]] auto mirrored(
    const transform& placement, vw::content::voxel_axis across
) -> transform {
    transform flipped = placement;
    flipped.set_position(mirrored(placement.get_position(), across));
    flipped.set_rotation(mirrored(placement.get_rotation(), across));
    return flipped;
}

}  // namespace

duplicate_entity_operation::duplicate_entity_operation(
    engine_type& engine,
    app_state& state,
    vw::content::model_library& library,
    const duplicate_entity_params& params
)
    : engine_(&engine), state_(&state), library_(&library), params_(params) {}

auto duplicate_entity_operation::execute() -> void {
    auto& scene = state_->scene;
    auto& world = engine_->get_world();

    const auto source = scene.name_to_entity.find(params_.name);
    const auto parent = scene.name_to_entity.find(params_.parent_name);
    if (source == scene.name_to_entity.end() || parent == scene.name_to_entity.end()) {
        return;
    }

    vw::content::vox_writer_plain writer;
    vw::content::vox_prefab_data copied = ecs::vox_serializer{
        world, writer, source->second, {.entity_names = scene.entity_to_name}
    }.extract();

    const vw::content::voxel_orientation turned = params_.mirror ?
        vw::content::mirrored_orientation(*params_.mirror) :
        vw::content::rotated_orientation(vw::content::voxel_axis::y, 0);

    auto& model_reg = world.resource<vw::content::model_registry>();

    std::vector<copied_node> planned;
    for (vw::content::vox_entity_data& data : copied.entities) {
        const auto renamed = params_.names.find(data.name);
        if (renamed == params_.names.end()) {
            return;
        }
        const ecs::entity original = scene.name_to_entity.at(data.name);
        remember_candidate(*engine_, *state_, original);

        copied_node node{
            .name      = renamed->second,
            .placement = world.get<ecs::transform_component>(original),
            .volume    = {},
            .sockets   = {},
        };

        if (world.has<ecs::model_component>(original)) {
            if (const auto held = world.system<ecs::model_system>().resource(original)) {
                node.volume = vw::content::reoriented(held, turned, model_reg);
            }
        }
        if (world.has<ecs::socket_component>(original)) {
            node.sockets = world.get<ecs::socket_component>(original).sockets;
        }
        if (world.has<ecs::collider_component>(original)) {
            node.colliders = world.get<ecs::collider_component>(original).boxes;
        }

        if (params_.mirror) {
            node.placement = mirrored(node.placement, *params_.mirror);
            for (ecs::socket_point& point : node.sockets) {
                point.position = mirrored(point.position, *params_.mirror);
                point.rotation = mirrored(point.rotation, *params_.mirror);
            }
            for (ecs::collider_box& box : node.colliders) {
                box.position = mirrored(box.position, *params_.mirror);
                box.rotation = mirrored(box.rotation, *params_.mirror);
            }
        }

        std::erase_if(data.tags, [](const vw::content::vox_tag& tag) {
            return tag.name == volume_tag;
        });
        for (vw::content::vox_tag& tag : data.tags) {
            if (tag.name == target_tag) {
                tag.value = renamed->second;
            }
        }

        const auto parent_copy = params_.names.find(data.parent_name);
        data.parent_name = parent_copy == params_.names.end() ? std::string{} : parent_copy->second;
        data.name        = renamed->second;

        planned.push_back(std::move(node));
    }

    copied.root_name = params_.names.at(params_.name);
    copied.rig.clear();
    copied.fsm_refs.clear();

    vw::content::vox_parser_plain parser;
    ecs::vox_deserializer deserializer{world, parser, *library_};
    auto made = deserializer.instantiate(copied, {});

    auto& socket_sys = world.system<ecs::socket_system>();

    for (const copied_node& node : planned) {
        const auto found = made.name_to_entity.find(node.name);
        if (found == made.name_to_entity.end()) {
            continue;
        }
        const ecs::entity ent = found->second;

        world.edit<ecs::transform_component>(ent) = node.placement;
        if (world.has<ecs::animation_target_component>(ent)) {
            world.edit<ecs::animation_target_component>(ent).rest = node.placement;
        }

        if (const auto* slot = world.try_get<ecs::variant_slot_component>(ent); slot != nullptr &&
            slot->selected < slot->candidates.size() &&
            slot->candidates[slot->selected].extension() == ".vox") {
            static_cast<void>(
                select_document_variant(*engine_, *state_, *library_, ent, slot->selected)
            );
        }

        if (node.volume) {
            if (!world.has<ecs::model_component>(ent)) {
                world.modify(ent).with<ecs::model_component>();
            }
            static_cast<void>(world.system<ecs::model_system>().assign_copy(
                ent, node.volume, vw::content::asset_ref{}
            ));
        }

        if (params_.mirror && world.has<ecs::collider_component>(ent)) {
            for (const ecs::collider_box& box : node.colliders) {
                world.edit<ecs::collider_component>(ent).set_box(box.name, box);
            }
        }

        if (params_.mirror && world.has<ecs::socket_component>(ent)) {
            for (const ecs::socket_point& point : node.sockets) {
                socket_sys.remove_socket(ent, point.name);
                socket_sys.add_socket(ent, point.name, point.position, point.rotation, point.scale);
            }
        }
    }

    const auto cached_count = state_->file.candidate_versions.size();
    for (std::size_t at = 0; at < cached_count; ++at) {
        const auto& cached  = state_->file.candidate_versions[at];
        const auto original = scene.entity_to_name.find(cached.node);
        if (original == scene.entity_to_name.end()) {
            continue;
        }
        const auto renamed = params_.names.find(original->second);
        if (renamed == params_.names.end()) {
            continue;
        }
        const auto target = made.name_to_entity.find(renamed->second);
        if (target == made.name_to_entity.end()) {
            continue;
        }
        auto retained = cached.version.retain();
        if (retained && params_.mirror) {
            auto& models = world.system<ecs::model_system>();
            auto built   = models.store().fork(cached.version);
            if (!built) {
                continue;
            }
            auto owner = models.store().create_dynamic(std::move(*built));
            if (!owner) {
                continue;
            }
            auto borrowed = vw::content::resource_from(models.store(), owner->reference());
            if (!borrowed) {
                continue;
            }
            const auto turned_volume = vw::content::reoriented(*borrowed, turned, model_reg);
            if (!turned_volume) {
                continue;
            }
            auto copied_content =
                vw::content::copy_model_content(models.store(), turned_volume.read());
            if (!copied_content) {
                continue;
            }
            auto transformed = models.store().create_dynamic(std::move(*copied_content));
            if (!transformed) {
                continue;
            }
            retained = models.store().acquire_read(transformed->reference());
        }
        if (retained) {
            const auto source_ref = cached.source;
            const auto aliases    = cached.aliases;
            state_->file.candidate_versions.push_back(
                {target->second, source_ref, std::move(*retained), aliases}
            );
        }
    }

    const auto top = made.name_to_entity.find(copied.root_name);
    if (top != made.name_to_entity.end()) {
        world.system<ecs::hierarchy_system>().set_parent(top->second, parent->second);
    }

    made_names_.clear();
    for (const auto& [name, ent] : made.name_to_entity) {
        scene.name_to_entity[name] = ent;
        scene.entity_to_name[ent]  = name;
        scene.entities.push_back(ent);
        made_names_.push_back(name);
    }

    selected_before_    = scene.selected_name;
    scene.selected_name = copied.root_name;

    state_->file.has_unsaved_changes = true;
}

auto duplicate_entity_operation::undo() -> void {
    auto& scene = state_->scene;
    auto& world = engine_->get_world();

    const auto top = scene.name_to_entity.find(params_.names.at(params_.name));
    if (top == scene.name_to_entity.end()) {
        return;
    }
    const std::vector<ecs::entity> doomed = collect_subtree(world, top->second);

    for (const std::string& name : made_names_) {
        const auto found = scene.name_to_entity.find(name);
        if (found == scene.name_to_entity.end()) {
            continue;
        }

        state_->sockets.erase_previews_for(name, world);
        scene.hidden_nodes.erase(name);
        scene.entity_to_name.erase(found->second);
        std::erase(scene.entities, found->second);
        scene.name_to_entity.erase(found);
    }

    std::erase_if(state_->file.candidate_versions, [&](const candidate_version& cached) {
        return std::ranges::contains(doomed, cached.node);
    });

    destroy_editor_entities(world, doomed);

    made_names_.clear();
    scene.selected_name = selected_before_;

    state_->file.has_unsaved_changes = true;
}

}  // namespace vw::sculptor
