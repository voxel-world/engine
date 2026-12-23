module vw.core;

import std;
import :model.edit;

namespace vw::content {

namespace {

auto draft_contains(
    vec3i size, vec3i at
) -> bool {
    return at.x >= 0 && at.y >= 0 && at.z >= 0 && at.x < size.x && at.y < size.y && at.z < size.z;
}

auto draft_error(
    vec3i size, int32 units
) -> std::optional<model_error> {
    if (size.x < 1 || size.y < 1 || size.z < 1 || size.x > 64 || size.y > 64 || size.z > 64)
        return model_error::invalid_extents;
    if (units < 1)
        return model_error::invalid_units;
    return {};
}

}  // namespace

model_draft::model_draft(
    vec3i size, int32 units
)
    : volume_{.size = size, .units = units} {
    constexpr auto side = voxel_page_size;
    volume_.page_counts = {
        (size.x + side - 1) / side, (size.y + side - 1) / side, (size.z + side - 1) / side
    };
    const auto counts = volume_.page_counts;
    volume_.pages.resize(static_cast<std::size_t>(counts.x * counts.y * counts.z));
}

auto model_draft::create(
    vec3i size, int32 units
) -> std::expected<model_draft, model_error> {
    if (const auto error = draft_error(size, units))
        return std::unexpected(*error);
    return model_draft{size, units};
}

auto copy_draft(
    model_view source
) -> std::expected<model_draft, model_error> {
    if (!source.valid())
        return std::unexpected(model_error::invalid_handle);
    auto result = model_draft::create(source.size(), source.world_units_per_voxel());
    if (!result)
        return std::unexpected(result.error());
    result->volume_.pivot = source.pivot();
    const auto counts     = result->volume_.page_counts;
    for (int32 z = 0; z < counts.z; ++z) {
        for (int32 y = 0; y < counts.y; ++y) {
            for (int32 x = 0; x < counts.x; ++x) {
                const vec3i at{x, y, z};
                auto& page       = result->volume_.pages[result->volume_.page_index(at)];
                const auto input = source.page_at(at);
                page.colors.assign(input.colors);
                page.materials.assign(input.materials);
                page.states.assign(input.states);
            }
        }
    }
    return result;
}

auto model_draft::set_page(
    vec3i page, const model_page_view& source
) -> std::expected<void, model_error> {
    if (!valid())
        return std::unexpected(model_error::invalid_handle);
    if (!draft_contains(volume_.page_counts, page))
        return std::unexpected(model_error::invalid_position);
    auto& target = volume_.pages[volume_.page_index(page)];
    target.colors.assign(source.colors);
    target.materials.assign(source.materials);
    target.states.assign(source.states);
    return {};
}

auto model_draft::set_voxel(
    vec3i position, voxel value
) -> std::expected<void, model_error> {
    if (!valid())
        return std::unexpected(model_error::invalid_handle);
    if (!draft_contains(volume_.size, position))
        return std::unexpected(model_error::invalid_position);
    if (value.color.is_empty())
        value = {};
    const auto at   = detail::voxel_page_of(position);
    auto& page      = volume_.pages[volume_.page_index(at)];
    const auto cell = detail::voxel_cell_of(position);
    if (page.colors.at(cell) != value.color || page.materials.at(cell) != value.material) {
        page.colors.set(cell, value.color, volume_.size, at);
        page.materials.set(cell, value.material, volume_.size, at);
        page.states.set(cell, {}, volume_.size, at);
    }
    return {};
}

auto model_draft::set_state(
    vec3i position, voxel_state value
) -> std::expected<void, model_error> {
    if (!valid())
        return std::unexpected(model_error::invalid_handle);
    if (!draft_contains(volume_.size, position))
        return std::unexpected(model_error::invalid_position);
    const auto at   = detail::voxel_page_of(position);
    auto& page      = volume_.pages[volume_.page_index(at)];
    const auto cell = detail::voxel_cell_of(position);
    if (!page.colors.at(cell).is_empty())
        page.states.set(cell, value, volume_.size, at);
    return {};
}

auto model_draft::set_pivot(
    vec3f pivot
) -> std::expected<void, model_error> {
    if (!valid())
        return std::unexpected(model_error::invalid_handle);
    if (!std::isfinite(pivot.x) || !std::isfinite(pivot.y) || !std::isfinite(pivot.z))
        return std::unexpected(model_error::invalid_pivot);
    volume_.pivot = pivot;
    return {};
}

auto model_draft::fill(
    voxel value
) -> std::expected<void, model_error> {
    if (!valid())
        return std::unexpected(model_error::invalid_handle);
    if (value.color.is_empty())
        value = {};
    for (auto& page : volume_.pages)
        page = {{value.color, {}, {}}, {value.material, {}, {}}, {}};
    return {};
}

auto model_draft::fill_page(
    vec3i page, voxel value
) -> std::expected<void, model_error> {
    if (!valid())
        return std::unexpected(model_error::invalid_handle);
    if (!draft_contains(volume_.page_counts, page))
        return std::unexpected(model_error::invalid_position);
    if (value.color.is_empty())
        value = {};
    volume_.pages[volume_.page_index(page)] = {{value.color, {}, {}}, {value.material, {}, {}}, {}};
    return {};
}

auto model_draft::compact_pages() -> uint32 {
    if (!valid())
        return 0;
    uint32 count      = 0;
    const auto counts = volume_.page_counts;
    for (int32 z = 0; z < counts.z; ++z) {
        for (int32 y = 0; y < counts.y; ++y) {
            for (int32 x = 0; x < counts.x; ++x) {
                const vec3i at{x, y, z};
                auto& page          = volume_.pages[volume_.page_index(at)];
                const auto extent   = detail::page_extent(volume_.size, at);
                const auto color    = page.colors.compact(extent);
                const auto material = page.materials.compact(extent);
                const auto state    = page.states.compact(extent);
                count += color || material || state;
                static_cast<void>(page.colors.code());
                static_cast<void>(page.materials.code());
                static_cast<void>(page.states.code());
            }
        }
    }
    return count;
}

auto model_draft::import_into_(
    voxel_content& content
) && -> void {
    const auto counts = volume_.page_counts;
    const auto view   = read();
    for (int32 z = 0; z < counts.z; ++z) {
        for (int32 y = 0; y < counts.y; ++y) {
            for (int32 x = 0; x < counts.x; ++x) {
                const vec3i at{x, y, z};
                const auto index = volume_.page_index(at);
                const auto page  = view.page_at(at);
                if (page.colors.is_uniform() && page.colors.uniform.is_empty())
                    continue;
                content.fill_page_raw_(x, y, z, voxel{page.colors.uniform, {}});
                if (page.colors.coded != nullptr) {
                    content.adopt_coded_page_(x, y, z, *page.colors.coded);
                } else if (!page.colors.is_uniform()) {
                    auto& colors = content.promote_to_dense(x, y, z);
                    if (page.extent == vec3i{voxel_page_size}) {
                        std::ranges::copy(page.colors.dense, colors.begin());
                    } else {
                        for (int32 lz = 0; lz < page.extent.z; ++lz) {
                            for (int32 ly = 0; ly < page.extent.y; ++ly) {
                                const auto row = voxel_page_local_index(0, ly, lz);
                                std::copy_n(
                                    page.colors.dense.begin() + row,
                                    page.extent.x,
                                    colors.begin() + row
                                );
                            }
                        }
                    }
                }
                const auto import_channel = [&](auto& target, auto channel) {
                    target.fill_page(index, channel.uniform);
                    if (channel.is_uniform())
                        return;
                    if (channel.coded != nullptr) {
                        target.adopt_coded(index, *channel.coded);
                        return;
                    }
                    for (int32 lz = 0; lz < page.extent.z; ++lz) {
                        for (int32 ly = 0; ly < page.extent.y; ++ly) {
                            for (int32 lx = 0; lx < page.extent.x; ++lx) {
                                const auto cell  = voxel_page_local_index(lx, ly, lz);
                                const auto value = channel.dense[static_cast<std::size_t>(cell)];
                                if (value != channel.uniform)
                                    target.set(index, cell, value);
                            }
                        }
                    }
                };
                import_channel(content.materials_, page.materials);
                import_channel(content.states_, page.states);
            }
        }
    }
    content.set_pivot(volume_.pivot);
    content.compact_pages();
    content.invalidate();
    volume_.pages.clear();
}

}  // namespace vw::content
