module vw.core;

import std;

namespace vw {

namespace {

constexpr auto missing_color = color{0xFF00FFFF};

constexpr std::string_view missing_name = "missing";

}  // namespace

color_catalog::color_catalog() : color_catalog(std::span<const color_def>{}) {}

color_catalog::color_catalog(
    std::span<const color_def> extra
) {
    if (extra.size() > color_capacity) {
        throw std::length_error("more colors than a byte holds");
    }
    rows_.reserve(color_capacity);
    for (uint32 value = 0; value < color_capacity; ++value) {
        rows_.push_back(
            color_def{
                color_id{static_cast<uint8>(value)},
                std::string{missing_name},
                missing_color,
            }
        );
    }

    for (const auto& entry : default_color_defs) {
        add_(color_def{entry.id, std::string{entry.name}, entry.value});
    }
    for (const color_def& definition : extra) {
        add_(definition);
    }

    groups_.assign(color_ids::groups.begin(), color_ids::groups.end());
}

auto color_catalog::add_(
    const color_def& definition
) -> void {
    if (const auto found = by_name_.find(definition.name);
        !definition.name.empty() && found != by_name_.end() && found->second != definition.id) {
        throw std::invalid_argument("a color name belongs to another id");
    }
    color_def& previous = rows_[definition.id.value];
    if (known_[definition.id.value] && previous.name != definition.name) {
        const auto old = by_name_.find(previous.name);
        if (old != by_name_.end() && old->second == definition.id) {
            by_name_.erase(old);
        }
    }
    previous = definition;
    known_.set(definition.id.value);
    if (!definition.name.empty()) {
        by_name_.insert_or_assign(definition.name, definition.id);
    }
}

auto color_catalog::find(
    std::string_view name
) const -> std::optional<color_id> {
    const auto it = by_name_.find(name);
    if (it == by_name_.end()) {
        return std::nullopt;
    }
    return it->second;
}

}  // namespace vw
