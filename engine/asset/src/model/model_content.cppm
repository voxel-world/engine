export module vw.asset:model.content;

import std;
import vw.core;
import :model.identity;
import :model.occupancy;
import :model.links;
import :model.materials;

export namespace vw::asset {

struct voxel_content_memory {
    uint64 color_payload_bytes             = 0;
    uint64 color_directory_bytes           = 0;
    uint64 color_directory_capacity_bytes  = 0;
    uint64 color_ownership_capacity_bytes  = 0;
    uint64 material_payload_bytes          = 0;
    uint64 material_capacity_bytes         = 0;
    uint64 state_payload_bytes             = 0;
    uint64 state_capacity_bytes            = 0;
    const void* material_backing_identity  = nullptr;
    uint64 material_backing_capacity_bytes = 0;
    const void* state_backing_identity     = nullptr;
    uint64 state_backing_capacity_bytes    = 0;
};

struct page_copy_counts {
    uint64 color    = 0;
    uint64 material = 0;
    uint64 state    = 0;
};

class voxel_content {
public:
    static constexpr int32 page_size   = voxel_page_size;
    static constexpr int32 page_volume = voxel_page_volume;
    using page_type                    = page_pool::page_type;

    voxel_content(
        page_pool& pool, int32 width, int32 height, int32 depth, int32 world_units_per_voxel = 1
    );
    ~voxel_content();

    voxel_content(const voxel_content&)                    = delete;
    auto operator=(const voxel_content&) -> voxel_content& = delete;

    [[nodiscard]] auto fork_shared() const -> voxel_content;
    auto prepare_read() -> void;
    [[nodiscard]] auto copy_counts() const -> page_copy_counts {
        return {copied_color_pages_, materials_.copied_pages(), states_.copied_pages()};
    }

    voxel_content(voxel_content&& other) noexcept;
    auto operator=(voxel_content&& other) noexcept -> voxel_content&;

    // см. docs/architecture/voxels.md#воксельные-данные-и-материалы
    auto set_voxel(int32 x, int32 y, int32 z, matter value) -> void;

    // см. docs/architecture/world.md#мировая-сетка

    auto set_voxel(
        vec3i pos, matter value
    ) -> void {
        set_voxel(pos.x, pos.y, pos.z, value);
    }

    auto set_voxel(
        int32 x, int32 y, int32 z, voxel v, material made_of
    ) -> void {
        set_voxel(x, y, z, matter{v, made_of});
    }

    auto set_voxel(
        vec3i pos, voxel v, material made_of
    ) -> void {
        set_voxel(pos.x, pos.y, pos.z, matter{v, made_of});
    }

    [[nodiscard]] auto get_matter(
        int32 x, int32 y, int32 z
    ) const -> matter {
        return matter{get_voxel(x, y, z), get_material(x, y, z)};
    }

    [[nodiscard]] auto get_matter(
        vec3i pos
    ) const -> matter {
        return get_matter(pos.x, pos.y, pos.z);
    }

    [[nodiscard]] auto get_material(
        int32 x, int32 y, int32 z
    ) const -> material {
        return materials_.get(
            static_cast<std::size_t>(page_index(x / page_size, y / page_size, z / page_size)),
            voxel_page_local_index(x % page_size, y % page_size, z % page_size)
        );
    }

    [[nodiscard]] auto get_material(
        vec3i pos
    ) const -> material {
        return get_material(pos.x, pos.y, pos.z);
    }

    [[nodiscard]] auto get_page_material(
        int32 px, int32 py, int32 pz
    ) const -> std::optional<material> {
        return materials_.whole_page(static_cast<std::size_t>(page_index(px, py, pz)));
    }

    // см. docs/architecture/voxels.md#воксельные-данные-и-материалы
    [[nodiscard]] auto get_state(
        int32 x, int32 y, int32 z
    ) const -> voxel_state {
        return states_.get(
            static_cast<std::size_t>(page_index(x / page_size, y / page_size, z / page_size)),
            voxel_page_local_index(x % page_size, y % page_size, z % page_size)
        );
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
        return states_.whole_page(static_cast<std::size_t>(page_index(px, py, pz)));
    }

    [[nodiscard]] auto get_voxel(
        int32 x, int32 y, int32 z
    ) const -> voxel {
        const auto& entry = pages_[page_index(x / page_size, y / page_size, z / page_size)];

        switch (entry.mode()) {
            case page_mode::empty:
                return voxel{};
            case page_mode::uniform:
                return entry.fill_voxel();
            default:
                return view_of(entry).voxel_at(x % page_size, y % page_size, z % page_size);
        }
    }

    [[nodiscard]] auto get_voxel(
        vec3i pos
    ) const -> voxel {
        return get_voxel(pos.x, pos.y, pos.z);
    }

    [[nodiscard]] auto is_empty(
        int32 x, int32 y, int32 z
    ) const -> bool {
        const auto& entry = pages_[page_index(x / page_size, y / page_size, z / page_size)];

        switch (entry.mode()) {
            case page_mode::empty:
                return true;
            case page_mode::uniform:
                return false;
            default:
                return view_of(entry)
                    .voxel_at(x % page_size, y % page_size, z % page_size)
                    .is_empty();
        }
    }

    [[nodiscard]] auto is_empty(
        vec3i pos
    ) const -> bool {
        return is_empty(pos.x, pos.y, pos.z);
    }

    [[nodiscard]] auto width() const -> int32 {
        return width_;
    }

    [[nodiscard]] auto height() const -> int32 {
        return height_;
    }

    [[nodiscard]] auto depth() const -> int32 {
        return depth_;
    }

    [[nodiscard]] auto size() const -> vec3i {
        return vec3i{width_, height_, depth_};
    }

    [[nodiscard]] auto world_units_per_voxel() const -> int32 {
        return world_units_per_voxel_;
    }

    [[nodiscard]] auto pivot() const -> const vec3f& {
        return pivot_;
    }

    auto set_pivot(
        const vec3f& pivot
    ) -> void {
        pivot_ = pivot;
    }

    auto compact_pages() -> uint32;
    [[nodiscard]] auto read_color_page(
        int32 x, int32 y, int32 z
    ) const -> voxel_channel_view<voxel> {
        const auto& entry = pages_[page_index(x, y, z)];
        return entry.mode() == page_mode::dense ?
            voxel_channel_view<voxel>{{}, pool_ptr_->get_dense(entry.dense_slot())} :
            voxel_channel_view<voxel>{entry.fill_voxel(), {}};
    }
    [[nodiscard]] auto read_material_page(
        int32 x, int32 y, int32 z
    ) const -> voxel_channel_view<material> {
        return materials_.read_page(static_cast<std::size_t>(page_index(x, y, z)));
    }
    [[nodiscard]] auto read_state_page(
        int32 x, int32 y, int32 z
    ) const -> voxel_channel_view<voxel_state> {
        return states_.read_page(static_cast<std::size_t>(page_index(x, y, z)));
    }
    [[nodiscard]] auto page_count() const -> std::size_t {
        return pages_.size();
    }
    [[nodiscard]] auto memory() const -> voxel_content_memory;

    [[nodiscard]] auto extract_face(spatial::cube::face face, face_occupancy& out) const -> bool;

    [[nodiscard]] auto scan_fill() const -> model_fill;

    [[nodiscard]] auto build_occupancy(chunk_occupancy& out) const -> bool;

    [[nodiscard]] auto build_rows_page_by_page(chunk_occupancy& out) const -> bool;

    // см. docs/architecture/render-diagnostics.md#затенение-углов-во-фрагменте
    auto build_bit_rows(std::span<uint32> out) const -> void;

    // см. docs/architecture/lighting.md#свет
    auto collect_emitters(
        const material_levels& emission_of_material, std::vector<emitting_voxel>& out
    ) const -> void;

    // см. docs/architecture/render-geometry.md#геометрия-и-мешинг
    [[nodiscard]] auto build_rows_of(chunk_occupancy& out, const material_set& wanted) const
        -> bool;

    [[nodiscard]] auto extract_face(
        spatial::cube::face face,
        face_occupancy& out,
        const material_set& wanted,
        face_occupancy& wanted_out
    ) const -> bool;

    [[nodiscard]] auto build_x_rows(
        chunk_occupancy& out, int32 px0, int32 px1, int32 pz0, int32 pz1
    ) const -> bool;

    [[nodiscard]] auto build_x_rows(
        chunk_occupancy& out
    ) const -> bool {
        return build_x_rows(out, 0, pages_x_, 0, pages_z_);
    }

    auto invalidate() -> void;

    auto fill(matter value) -> void;

    auto clone_pages_from(const voxel_content& source) -> void;

    // см. docs/architecture/render-scene.md#камера-свет-и-ресурсы-кадра

    [[nodiscard]] auto get_page_mode(
        int32 px, int32 py, int32 pz
    ) const -> page_mode {
        return pages_[page_index(px, py, pz)].mode();
    }

    [[nodiscard]] auto get_page_fill(
        int32 px, int32 py, int32 pz
    ) const -> voxel {
        return pages_[page_index(px, py, pz)].fill_voxel();
    }

    [[nodiscard]] auto get_page(
        int32 px, int32 py, int32 pz
    ) const -> page_view {
        return view_of(pages_[page_index(px, py, pz)]);
    }

    [[nodiscard]] auto pages_x() const -> int32 {
        return pages_x_;
    }

    [[nodiscard]] auto pages_y() const -> int32 {
        return pages_y_;
    }

    [[nodiscard]] auto pages_z() const -> int32 {
        return pages_z_;
    }

private:
    friend class model;
    friend class model_edit_session;

    auto set_voxel_raw_(int32 x, int32 y, int32 z, matter value) -> void;
    auto fill_page_raw_(int32 px, int32 py, int32 pz, matter value) -> void;

    [[nodiscard]] auto page_index(
        int32 px, int32 py, int32 pz
    ) const -> int32 {
        return px + (py * pages_x_) + (pz * pages_x_ * pages_y_);
    }

    [[nodiscard]] auto view_of(
        const page_entry& entry
    ) const -> page_view {
        return entry.mode() == page_mode::dense ?
            page_view{pool_ptr_->get_dense(entry.dense_slot())} :
            page_view{};
    }

    auto ensure_writable_(int32 page) -> void;
    auto release_page_(page_entry entry) -> void;
    auto release_all_pages_() -> void;
    auto promote_to_dense(int32 px, int32 py, int32 pz) -> page_type&;

    page_pool* pool_ptr_;
    int32 width_{0}, height_{0}, depth_{0};
    int32 world_units_per_voxel_{1};
    vec3f pivot_{0.0F, 0.0F, 0.0F};
    int32 pages_x_{0}, pages_y_{0}, pages_z_{0};
    std::vector<page_entry> pages_;
    std::vector<uint32> owned_dense_;
    mutable std::vector<uint8> writable_dense_;
    uint64 copied_color_pages_ = 0;
    material_layer materials_;
    state_layer states_;
    mutable model_fill fill_ = model_fill::mixed;
    mutable bool fill_known_ = false;
};

}  // namespace vw::asset
