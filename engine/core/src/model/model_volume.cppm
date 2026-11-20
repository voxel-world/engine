export module vw.core:model.volume;

import std;
import :types;
import :vector;
import :spatial.cube;
import :voxel.colors;
import :voxel.catalog;
import :voxel.materials;
import :model.identity;
import :model.occupancy;
import :model.content;
import :model.store;

export namespace vw::content {

class model {
public:
    static constexpr int32 page_size   = voxel_page_size;
    static constexpr int32 page_volume = voxel_page_volume;
    using page_type                    = page_pool::page_type;

    model(
        model_identity_pool& identity_pool,
        page_pool& pool,
        int32 width,
        int32 height,
        int32 depth,
        int32 world_units_per_voxel = 1
    );
    ~model();

    model(const model&)                    = delete;
    auto operator=(const model&) -> model& = delete;

    model(model&& other) noexcept;
    auto operator=(model&& other) noexcept -> model&;

    auto set_voxel(int32 x, int32 y, int32 z, voxel value) -> void;

    // см. docs/architecture/world.md#мировая-сетка
    auto mark_changed() -> void;

    auto set_voxel(
        vec3i pos, voxel value
    ) -> void {
        set_voxel(pos.x, pos.y, pos.z, value);
    }

    auto set_voxel(
        int32 x, int32 y, int32 z, color_id v, material_id material
    ) -> void {
        set_voxel(x, y, z, voxel{v, material});
    }

    auto set_voxel(
        vec3i pos, color_id v, material_id material
    ) -> void {
        set_voxel(pos.x, pos.y, pos.z, voxel{v, material});
    }

    [[nodiscard]] auto get_voxel(
        int32 x, int32 y, int32 z
    ) const -> voxel {
        return voxel{get_color(x, y, z), get_material(x, y, z)};
    }

    [[nodiscard]] auto get_voxel(
        vec3i pos
    ) const -> voxel {
        return get_voxel(pos.x, pos.y, pos.z);
    }

    [[nodiscard]] auto get_material(
        int32 x, int32 y, int32 z
    ) const -> material_id {
        return content_.get_material(x, y, z);
    }

    [[nodiscard]] auto get_material(
        vec3i pos
    ) const -> material_id {
        return get_material(pos.x, pos.y, pos.z);
    }

    [[nodiscard]] auto get_page_material(
        int32 px, int32 py, int32 pz
    ) const -> std::optional<material_id> {
        return content_.get_page_material(px, py, pz);
    }

    [[nodiscard]] auto get_state(
        int32 x, int32 y, int32 z
    ) const -> voxel_state {
        return content_.get_state(x, y, z);
    }

    [[nodiscard]] auto get_state(
        vec3i pos
    ) const -> voxel_state {
        return get_state(pos.x, pos.y, pos.z);
    }

    auto set_state(int32 x, int32 y, int32 z, voxel_state state) -> void;

    auto set_state(
        vec3i pos, voxel_state state
    ) -> void {
        set_state(pos.x, pos.y, pos.z, state);
    }

    [[nodiscard]] auto get_page_state(
        int32 px, int32 py, int32 pz
    ) const -> std::optional<voxel_state> {
        return content_.get_page_state(px, py, pz);
    }

    [[nodiscard]] auto get_color(
        int32 x, int32 y, int32 z
    ) const -> color_id {
        return content_.get_color(x, y, z);
    }

    [[nodiscard]] auto get_color(
        vec3i pos
    ) const -> color_id {
        return get_color(pos.x, pos.y, pos.z);
    }

    [[nodiscard]] auto is_empty(
        int32 x, int32 y, int32 z
    ) const -> bool {
        return content_.is_empty(x, y, z);
    }

    [[nodiscard]] auto is_empty(
        vec3i pos
    ) const -> bool {
        return is_empty(pos.x, pos.y, pos.z);
    }

    [[nodiscard]] auto width() const -> int32 {
        return content_.width();
    }

    [[nodiscard]] auto height() const -> int32 {
        return content_.height();
    }

    [[nodiscard]] auto depth() const -> int32 {
        return content_.depth();
    }

    [[nodiscard]] auto size() const -> vec3i {
        return content_.size();
    }

    [[nodiscard]] auto world_units_per_voxel() const -> int32 {
        return content_.world_units_per_voxel();
    }

    [[nodiscard]] auto pivot() const -> const vec3f& {
        return content_.pivot();
    }

    auto set_pivot(
        const vec3f& pivot
    ) -> void {
        content_.set_pivot(pivot);
    }

    auto compact_pages() -> uint32;

    [[nodiscard]] auto extract_face(spatial::cube::face face, face_occupancy& out) const -> bool;

    [[nodiscard]] auto scan_fill() const -> model_fill;

    [[nodiscard]] auto build_occupancy(voxel_occupancy& out) const -> bool;

    [[nodiscard]] auto build_rows_page_by_page(voxel_occupancy& out) const -> bool;

    auto build_bit_rows(std::span<uint32> out) const -> void;

    auto collect_emitters(
        const material_levels& emission_of_material, std::vector<emitting_voxel>& out
    ) const -> void;

    [[nodiscard]] auto build_rows_of(voxel_occupancy& out, const material_set& wanted) const
        -> bool;

    [[nodiscard]] auto extract_face(
        spatial::cube::face face,
        face_occupancy& out,
        const material_set& wanted,
        face_occupancy& wanted_out
    ) const -> bool;

    [[nodiscard]] auto build_x_rows(
        voxel_occupancy& out, int32 px0, int32 px1, int32 pz0, int32 pz1
    ) const -> bool;

    [[nodiscard]] auto build_x_rows(
        voxel_occupancy& out
    ) const -> bool {
        return content_.build_x_rows(out);
    }

    auto invalidate() -> void;

    auto fill(voxel value) -> void;

    [[nodiscard]] auto get_identity() const -> model_identity {
        return identity_;
    }

    auto clone_pages_from(const model& source) -> void;

    [[nodiscard]] auto snapshot() const -> std::unique_ptr<model>;

    [[nodiscard]] auto get_page_mode(
        int32 px, int32 py, int32 pz
    ) const -> page_mode {
        return content_.get_page_mode(px, py, pz);
    }

    [[nodiscard]] auto get_page_color(
        int32 px, int32 py, int32 pz
    ) const -> color_id {
        return content_.get_page_color(px, py, pz);
    }

    [[nodiscard]] auto get_page(
        int32 px, int32 py, int32 pz
    ) const -> page_view {
        return content_.get_page(px, py, pz);
    }

    [[nodiscard]] auto pages_x() const -> int32 {
        return content_.pages_x();
    }

    [[nodiscard]] auto pages_y() const -> int32 {
        return content_.pages_y();
    }

    [[nodiscard]] auto pages_z() const -> int32 {
        return content_.pages_z();
    }

    [[nodiscard]] auto read_view() const -> content_read_view {
        return content_read_view{&content_, identity_.generation};
    }

    [[nodiscard]] auto content() const -> const voxel_content& {
        return content_;
    }

private:
    friend class model_writer;
    friend class model_edit_access;
    friend class model_resource;
    auto set_voxel_raw_(int32 x, int32 y, int32 z, voxel value) -> void;
    auto fill_page_raw_(int32 px, int32 py, int32 pz, voxel value) -> void;
    auto increment_generation_() -> void;
    model_identity_pool* identity_pool_;
    model_identity identity_;
    voxel_content content_;
};

class model_registry {
public:
    [[nodiscard]] auto has(std::string_view name) const -> bool;
    [[nodiscard]] auto get(std::string_view name) const -> std::shared_ptr<model>;

    [[nodiscard]] auto create(std::string_view name, int32 width, int32 height, int32 depth)
        -> std::shared_ptr<model>;
    [[nodiscard]] auto create(std::string_view name, vec3i size) -> std::shared_ptr<model>;
    [[nodiscard]] auto create_unnamed(int32 width, int32 height, int32 depth)
        -> std::shared_ptr<model>;
    [[nodiscard]] auto create_unnamed(vec3i size) -> std::shared_ptr<model>;
    [[nodiscard]] auto create_clone(std::string_view name) -> std::shared_ptr<model>;

    auto erase(std::string_view name) -> void;

    [[nodiscard]] auto get_identity_pool() -> model_identity_pool& {
        return identity_pool_;
    }

    [[nodiscard]] auto get_page_pool() -> page_pool& {
        return page_pool_;
    }

private:
    model_identity_pool identity_pool_;
    page_pool page_pool_;
    string_map<std::shared_ptr<model>> models_;
};

}  // namespace vw::content
