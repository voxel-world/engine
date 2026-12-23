module vw.core;

import std;

namespace vw {

material_catalog::material_catalog() : material_catalog(std::span<const material_def>{}) {}

material_catalog::material_catalog(
    std::span<const material_def> extra
) {
    if (extra.size() > static_cast<std::size_t>(material_capacity)) {
        throw std::length_error("more materials than a byte holds");
    }
    rows_.resize(material_capacity);
    for (uint32 value = 0; value < static_cast<uint32>(material_capacity); ++value) {
        rows_[value].id = material_id{static_cast<uint8>(value)};
    }
    for (const auto& entry : default_material_defs) {
        add_(
            material_def{
                material_id{entry.id},
                std::string{entry.name},
                entry.halo,
                entry.light_range,
                entry.sways
            }
        );
    }
    for (const auto& definition : extra) {
        add_(definition);
    }
}

auto material_catalog::add_(
    const material_def& definition
) -> void {
    if (const auto found = by_name_.find(definition.name);
        !definition.name.empty() && found != by_name_.end() && found->second != definition.id) {
        throw std::invalid_argument("a material name belongs to another id");
    }
    auto& previous = rows_[definition.id.value];
    if (known_[definition.id.value] && previous.name != definition.name) {
        const auto found = by_name_.find(previous.name);
        if (found != by_name_.end() && found->second == definition.id) {
            by_name_.erase(found);
        }
    }
    previous = definition;
    known_.set(definition.id.value);
    if (!definition.name.empty()) {
        by_name_.insert_or_assign(definition.name, definition.id);
    }
    swaying_.set(definition.id.value, definition.sways);
    emission_[definition.id.value] = light_level_of(definition.light_range);
}

auto material_catalog::find(
    std::string_view name
) const -> std::optional<material_id> {
    const auto found = by_name_.find(name);
    return found == by_name_.end() ? std::nullopt : std::optional{found->second};
}

}  // namespace vw
