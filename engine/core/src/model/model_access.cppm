export module vw.core:model.access;

import std;
import :types;
import :vector;
import :voxel.colors;
import :voxel.catalog;
import :voxel.materials;
import :model;
import :model.content;
import :model.edit;

export namespace vw::content {

class model_draft {
public:
    model_draft(model_draft&&) noexcept                    = default;
    auto operator=(model_draft&&) noexcept -> model_draft& = default;

    [[nodiscard]] static auto create(vec3i size, int32 units = 1)
        -> std::expected<model_draft, model_error>;
    [[nodiscard]] auto valid() const -> bool {
        return !volume_.pages.empty();
    }
    [[nodiscard]] auto read() const -> model_view {
        return valid() ? model_view{volume_} : model_view{};
    }
    auto set_voxel(vec3i position, voxel value) -> std::expected<void, model_error>;
    auto set_state(vec3i position, voxel_state value) -> std::expected<void, model_error>;
    auto set_pivot(vec3f pivot) -> std::expected<void, model_error>;
    auto fill(voxel value) -> std::expected<void, model_error>;
    auto fill_page(vec3i page, voxel value) -> std::expected<void, model_error>;
    auto set_page(vec3i page, const model_page_view& source) -> std::expected<void, model_error>;
    auto compact_pages() -> uint32;

private:
    explicit model_draft(vec3i size, int32 units);
    friend auto copy_draft(model_view source) -> std::expected<model_draft, model_error>;
    friend class model_store;
    friend class model_owner;
    auto import_into_(voxel_content& content) && -> void;

    detail::draft_volume volume_;
};

[[nodiscard]] auto copy_draft(model_view source) -> std::expected<model_draft, model_error>;

[[nodiscard]] auto occupied_bounds(model_view source) -> std::optional<voxel_bounds>;

[[nodiscard]] auto trimmed(model_view source) -> std::optional<model_draft>;

[[nodiscard]] auto reoriented(model_view source, const voxel_orientation& how)
    -> std::expected<model_draft, model_error>;

[[nodiscard]] auto edited(model_view source, std::span<const voxel_edit> edits)
    -> std::expected<model_draft, model_error>;

[[nodiscard]] auto resized(model_view source, vec3i grown_at_min, vec3i grown_at_max)
    -> std::expected<model_draft, model_error>;

}  // namespace vw::content
