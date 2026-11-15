export module vw.world:components.variant;

import std;

import vw.core;
import vw.world.content;
import :ecs;

export namespace vw::ecs {

struct variant_slot_component final {
    [[nodiscard]] auto selected_ref() const -> const ::vw::content::asset_ref& {
        static const ::vw::content::asset_ref none;
        return selected < candidates.size() ? candidates[selected] : none;
    }

    std::string name;
    std::vector<::vw::content::asset_ref> candidates;
    std::size_t selected = 0;
    std::vector<std::string> required_targets;
    std::vector<std::string> required_sockets;
    std::vector<entity> content;
};

auto replace_candidates(
    variant_slot_component& slot, std::vector<::vw::content::asset_ref> candidates
) -> bool;

struct slot_content_component final {
    entity owner;
};

}  // namespace vw::ecs
