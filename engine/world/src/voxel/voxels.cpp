module vw.world.content;

import std;

namespace vw {

namespace {

constexpr auto missing_color = color{0xFF00FFFF};

constexpr std::string_view missing_name = "missing";

}  // namespace

voxel_registry::voxel_registry() : voxel_registry(std::span<const voxel_type>{}) {}

voxel_registry::voxel_registry(
    std::span<const voxel_type> extra
) {
    by_value_.reserve(voxel_type_capacity);
    for (uint32 value = 0; value < voxel_type_capacity; ++value) {
        by_value_.push_back(
            voxel_type{
                voxel{static_cast<uint8>(value)},
                std::string{missing_name},
                missing_color,
            }
        );
    }

    for (const auto& entry : default_voxel_catalog) {
        add_(voxel_type{entry.id, std::string{entry.name}, entry.clr});
    }
    for (const voxel_type& type : extra) {
        add_(type);
    }

    groups_.assign(voxels::groups.begin(), voxels::groups.end());
}

auto voxel_registry::add_(
    const voxel_type& type
) -> void {
    voxel_type& previous = by_value_[type.id.value];
    if (known_[type.id.value] && previous.name != type.name) {
        const auto old = by_name_.find(previous.name);
        if (old != by_name_.end() && old->second == type.id) {
            by_name_.erase(old);
        }
    }
    previous = type;
    known_.set(type.id.value);
    by_name_.insert_or_assign(type.name, type.id);
}

auto default_voxel_registry() -> const voxel_registry& {
    static const voxel_registry registry;
    return registry;
}

auto voxel_registry::find(
    std::string_view name
) const -> std::optional<voxel> {
    const auto it = by_name_.find(name);
    if (it == by_name_.end()) {
        return std::nullopt;
    }
    return it->second;
}

}  // namespace vw
