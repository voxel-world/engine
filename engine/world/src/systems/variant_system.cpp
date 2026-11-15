module vw.world;

import std;

import vw.core;
import vw.world.content;
import :ecs;

namespace vw::ecs {

variant_system::variant_system(
    world& w
)
    : world_(&w) {}

auto replace_candidates(
    variant_slot_component& slot, std::vector<::vw::content::asset_ref> candidates
) -> bool {
    const auto chosen = slot.selected_ref();

    slot.candidates = std::move(candidates);

    const auto it = std::ranges::find(slot.candidates, chosen);
    if (it != slot.candidates.end()) {
        slot.selected =
            static_cast<std::size_t>(std::ranges::distance(slot.candidates.begin(), it));
        return false;
    }

    slot.selected =
        slot.candidates.empty() ? 0 : std::min(slot.selected, slot.candidates.size() - 1);
    return true;
}

auto check_candidate(
    const variant_slot_component& slot, const ::vw::content::vox_prefab_data& candidate
) -> variant_report {
    std::unordered_set<std::string_view> targets;
    std::unordered_set<std::string_view> sockets;

    for (const auto& node : candidate.entities) {
        for (const auto& tag : node.tags) {
            if (tag.name == "anim_target") {
                targets.insert(tag.value);
            } else if (tag.name == "socket") {
                sockets.insert(tag.value);
            }
        }
    }

    variant_report report;

    for (const auto& required : slot.required_targets) {
        if (!targets.contains(required)) {
            report.missing_targets.push_back(required);
        }
    }

    for (const auto& required : slot.required_sockets) {
        if (!sockets.contains(required)) {
            report.missing_sockets.push_back(required);
        }
    }

    return report;
}

auto variant_system::mark_content(
    entity content, entity owner
) -> void {
    world_->modify(content).with<slot_content_component>();
    world_->registry().get<slot_content_component>(content).owner = owner;
}

auto variant_system::apply(
    entity ent, ::vw::content::model_library& library, std::size_t index, model_instance_mode models
) -> std::expected<void, variant_error> {
    auto& registry = world_->registry();
    if (!registry.has<variant_slot_component>(ent)) {
        return std::unexpected(variant_error::no_slot);
    }

    auto& slot = registry.get<variant_slot_component>(ent);
    if (index >= slot.candidates.size()) {
        return std::unexpected(variant_error::out_of_range);
    }

    const auto& ref = slot.candidates[index];
    if (ref.extension() != ".voxm") {
        return std::unexpected(variant_error::unsupported_kind);
    }

    auto loaded = models == model_instance_mode::static_instance ?
        library.load_static_resource(ref) :
        library.load_resource(ref);
    if (!loaded.has_value()) {
        return std::unexpected(variant_error::load_failed);
    }

    const bool editable = models == model_instance_mode::editable_instance ||
        (models == model_instance_mode::library_default &&
         library.mode() == ::vw::content::model_library_mode::editor_document);
    const auto bound = editable ?
        world_->system<model_system>().assign_copy(ent, *loaded, ref) :
        world_->system<model_system>().bind(ent, *loaded, ref);
    if (!bound) {
        return std::unexpected(variant_error::binding_failed);
    }

    slot.selected = index;

    return {};
}

auto variant_system::update(
    float32
) -> void {}

}  // namespace vw::ecs
