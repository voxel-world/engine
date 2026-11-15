export module vw.world:systems.variant;

import std;

import vw.core;
import vw.world.content;
import :ecs;
import :components;

export namespace vw::ecs {

class world;

enum class variant_error : uint8 {
    no_slot,
    out_of_range,
    load_failed,
    binding_failed,

    unsupported_kind,

    contract_unmet,
};

struct variant_report {
    std::vector<std::string> missing_targets;
    std::vector<std::string> missing_sockets;

    [[nodiscard]] auto ok() const -> bool {
        return missing_targets.empty() && missing_sockets.empty();
    }
};

[[nodiscard]] auto check_candidate(
    const variant_slot_component& slot, const ::vw::content::vox_prefab_data& candidate
) -> variant_report;

class variant_system {
public:
    static constexpr std::string_view system_name = "variant";

    explicit variant_system(world& w);

    auto mark_content(entity content, entity owner) -> void;

    auto apply(
        entity ent,
        ::vw::content::model_library& library,
        std::size_t index,
        model_instance_mode models = model_instance_mode::library_default
    ) -> std::expected<void, variant_error>;

    auto update(float32 dt) -> void;

private:
    world* world_;
};

}  // namespace vw::ecs
