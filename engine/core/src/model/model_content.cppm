export module vw.core:model.content;

import std;
import :types;
import :vector;
import :spatial.cube;
import :color.color;
import :voxel.colors;
import :voxel.catalog;
import :voxel.materials;
import :model.pages;
import :model.occupancy;
import :model.materials;

namespace vw::content::detail {
struct model_view_access;
}

export namespace vw::content {
class model;
class model_store;
class model_owner;
class model_snapshot;
class model_edit;
class model_draft;
}  // namespace vw::content

namespace vw::content {

export struct voxel_content_memory {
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
    uint64 color       = 0;
    uint64 material_id = 0;
    uint64 state       = 0;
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

    auto set_voxel(int32 x, int32 y, int32 z, voxel value) -> void;

    // см. docs/architecture/world.md#мировая-сетка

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
        return materials_.get(
            static_cast<std::size_t>(page_index(x / page_size, y / page_size, z / page_size)),
            voxel_page_local_index(x % page_size, y % page_size, z % page_size)
        );
    }

    [[nodiscard]] auto get_material(
        vec3i pos
    ) const -> material_id {
        return get_material(pos.x, pos.y, pos.z);
    }

    [[nodiscard]] auto get_page_material(
        int32 px, int32 py, int32 pz
    ) const -> std::optional<material_id> {
        return materials_.whole_page(static_cast<std::size_t>(page_index(px, py, pz)));
    }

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

    [[nodiscard]] auto get_color(
        int32 x, int32 y, int32 z
    ) const -> color_id {
        const auto& entry = pages_[page_index(x / page_size, y / page_size, z / page_size)];

        switch (entry.mode()) {
            case page_mode::empty:
                return color_id{};
            case page_mode::uniform:
                return entry.fill_color();
            case page_mode::coded:
                return pool_ptr_->get_coded(entry.dense_slot())
                    .at(static_cast<std::size_t>(
                        voxel_page_local_index(x % page_size, y % page_size, z % page_size)
                    ));
            default:
                return view_of(entry).color_at(x % page_size, y % page_size, z % page_size);
        }
    }

    [[nodiscard]] auto get_color(
        vec3i pos
    ) const -> color_id {
        return get_color(pos.x, pos.y, pos.z);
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
            case page_mode::coded:
                return pool_ptr_->get_coded(entry.dense_slot())
                    .at(static_cast<std::size_t>(
                        voxel_page_local_index(x % page_size, y % page_size, z % page_size)
                    ))
                    .is_empty();
            default:
                return view_of(entry)
                    .color_at(x % page_size, y % page_size, z % page_size)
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
    ) const -> voxel_channel_view<color_id> {
        const auto& entry = pages_[page_index(x, y, z)];
        switch (entry.mode()) {
            case page_mode::dense:
                return {{}, pool_ptr_->get_dense(entry.dense_slot())};
            case page_mode::coded:
                return {{}, {}, &pool_ptr_->get_coded(entry.dense_slot())};
            default:
                return {entry.fill_color(), {}};
        }
    }
    [[nodiscard]] auto read_material_page(
        int32 x, int32 y, int32 z
    ) const -> voxel_channel_view<material_id> {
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
        return build_x_rows(out, 0, pages_x_, 0, pages_z_);
    }

    auto invalidate() -> void;

    auto fill(voxel value) -> void;

    auto clone_pages_from(const voxel_content& source) -> void;

    [[nodiscard]] auto get_page_mode(
        int32 px, int32 py, int32 pz
    ) const -> page_mode {
        return pages_[page_index(px, py, pz)].mode();
    }

    [[nodiscard]] auto get_page_color(
        int32 px, int32 py, int32 pz
    ) const -> color_id {
        return pages_[page_index(px, py, pz)].fill_color();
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
    friend struct detail::model_view_access;
    friend class model_draft;
    friend class model_edit;

    auto set_voxel_raw_(int32 x, int32 y, int32 z, voxel value) -> void;
    auto fill_page_raw_(int32 px, int32 py, int32 pz, voxel value) -> void;

    [[nodiscard]] auto page_index(
        int32 px, int32 py, int32 pz
    ) const -> int32 {
        return px + (py * pages_x_) + (pz * pages_x_ * pages_y_);
    }

    [[nodiscard]] auto view_of(
        const page_entry& entry
    ) const -> page_view {
        switch (entry.mode()) {
            case page_mode::dense:
                return page_view{pool_ptr_->get_dense(entry.dense_slot())};
            case page_mode::coded:
                return page_view{pool_ptr_->get_coded(entry.dense_slot())};
            default:
                return page_view{};
        }
    }

    auto adopt_coded_page_(int32 px, int32 py, int32 pz, const page_pool::coded_type& cells)
        -> void;
    auto code_pages_(bool only_written) -> uint32;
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
    std::vector<uint32> owned_coded_;
    mutable std::vector<uint8> writable_dense_;
    uint64 copied_color_pages_ = 0;
    material_layer materials_;
    state_layer states_;
    mutable model_fill fill_ = model_fill::mixed;
    mutable bool fill_known_ = false;
};

export struct model_page_view {
    vec3i extent;
    voxel_channel_view<color_id> colors;
    voxel_channel_view<material_id> materials;
    voxel_channel_view<voxel_state> states;
};

}  // namespace vw::content

namespace vw::content::detail {

[[nodiscard]] constexpr auto page_extent(
    vec3i size, vec3i page
) -> vec3i {
    return {
        std::min(voxel_page_size, size.x - page.x * voxel_page_size),
        std::min(voxel_page_size, size.y - page.y * voxel_page_size),
        std::min(voxel_page_size, size.z - page.z * voxel_page_size)
    };
}

template <typename T>
struct draft_channel {
    T uniform{};
    std::unique_ptr<std::array<T, voxel_page_volume>> dense;
    std::unique_ptr<page_dictionary<T>> coded{};

    [[nodiscard]] auto read() const -> voxel_channel_view<T> {
        return {uniform, dense ? std::span<const T>{*dense} : std::span<const T>{}, coded.get()};
    }

    [[nodiscard]] auto at(
        std::size_t cell
    ) const -> T {
        if (coded) {
            return coded->at(cell);
        }
        return dense ? (*dense)[cell] : uniform;
    }

    auto assign(
        voxel_channel_view<T> source
    ) -> void {
        uniform = source.uniform;
        dense.reset();
        coded.reset();
        if (source.coded != nullptr) {
            coded = std::make_unique<page_dictionary<T>>(*source.coded);
        } else if (!source.dense.empty()) {
            dense = std::make_unique<std::array<T, voxel_page_volume>>();
            std::ranges::copy(source.dense, dense->begin());
        }
    }

    auto code() -> bool {
        if (!dense) {
            return false;
        }
        auto packed = std::make_unique<page_dictionary<T>>();
        if (!page_dictionary<T>::encode(*dense, *packed)) {
            return false;
        }
        dense.reset();
        coded = std::move(packed);
        return true;
    }

    auto set(
        std::size_t cell, T value, vec3i size, vec3i page
    ) -> void {
        if (coded) {
            if (coded->at(cell) == value)
                return;
            dense = std::make_unique<std::array<T, voxel_page_volume>>();
            coded->expand(*dense);
            coded.reset();
        }
        if (!dense) {
            if (value == uniform)
                return;
            dense = std::make_unique<std::array<T, voxel_page_volume>>();
            if (uniform != T{}) {
                const auto extent = page_extent(size, page);
                if (extent == vec3i{voxel_page_size}) {
                    dense->fill(uniform);
                } else {
                    for (int32 z = 0; z < extent.z; ++z)
                        for (int32 y = 0; y < extent.y; ++y)
                            std::fill_n(
                                dense->begin() + voxel_page_local_index(0, y, z), extent.x, uniform
                            );
                }
            }
        }
        (*dense)[cell] = value;
    }

    auto compact(
        vec3i extent
    ) -> bool {
        if (coded) {
            if (coded->count != 1)
                return false;
            *this = {coded->values[0], {}, {}};
            return true;
        }
        if (!dense)
            return false;
        const auto first   = dense->front();
        const auto matches = [first](T value) { return value == first; };
        if (extent == vec3i{voxel_page_size}) {
            if (!std::ranges::all_of(*dense, matches))
                return false;
        } else {
            for (int32 z = 0; z < extent.z; ++z) {
                for (int32 y = 0; y < extent.y; ++y) {
                    const auto row = dense->begin() + voxel_page_local_index(0, y, z);
                    if (!std::all_of(row, row + extent.x, matches))
                        return false;
                }
            }
        }
        *this = {first, {}, {}};
        return true;
    }
};

struct draft_page {
    draft_channel<color_id> colors;
    draft_channel<material_id> materials;
    draft_channel<voxel_state> states;
};

struct draft_volume {
    vec3i size;
    int32 units;
    vec3f pivot{};
    vec3i page_counts;
    std::vector<draft_page> pages;

    [[nodiscard]] auto page_index(
        vec3i page
    ) const -> std::size_t {
        return static_cast<std::size_t>(page.x + page_counts.x * (page.y + page_counts.y * page.z));
    }
};

[[nodiscard]] constexpr auto voxel_page_of(
    vec3i p
) -> vec3i {
    return {p.x / voxel_page_size, p.y / voxel_page_size, p.z / voxel_page_size};
}

[[nodiscard]] constexpr auto voxel_cell_of(
    vec3i p
) -> std::size_t {
    return static_cast<std::size_t>(
        voxel_page_local_index(p.x % voxel_page_size, p.y % voxel_page_size, p.z % voxel_page_size)
    );
}

}  // namespace vw::content::detail

export namespace vw::content {

class model_view {
public:
    model_view() = default;
    [[nodiscard]] auto valid() const -> bool {
        return content_ != nullptr || draft_ != nullptr;
    }
    [[nodiscard]] auto size() const -> vec3i {
        return content_ ? content_->size() : draft_->size;
    }
    [[nodiscard]] auto pivot() const -> vec3f {
        return content_ ? content_->pivot() : draft_->pivot;
    }
    [[nodiscard]] auto world_units_per_voxel() const -> int32 {
        return content_ ? content_->world_units_per_voxel() : draft_->units;
    }
    [[nodiscard]] auto revision() const -> uint64 {
        return revision_;
    }
    [[nodiscard]] auto voxel_at(
        vec3i pos
    ) const -> voxel {
        if (content_)
            return content_->get_voxel(pos);
        const auto& page = draft_->pages[draft_->page_index(detail::voxel_page_of(pos))];
        const auto cell  = detail::voxel_cell_of(pos);
        return {page.colors.at(cell), page.materials.at(cell)};
    }
    [[nodiscard]] auto state_at(
        vec3i pos
    ) const -> voxel_state {
        if (content_)
            return content_->get_state(pos);
        return draft_->pages[draft_->page_index(detail::voxel_page_of(pos))].states.at(
            detail::voxel_cell_of(pos)
        );
    }
    [[nodiscard]] auto page_at(
        vec3i page
    ) const -> model_page_view {
        const auto extent = detail::page_extent(size(), page);
        if (content_)
            return {
                extent,
                content_->read_color_page(page.x, page.y, page.z),
                content_->read_material_page(page.x, page.y, page.z),
                content_->read_state_page(page.x, page.y, page.z)
            };
        const auto& entry = draft_->pages[draft_->page_index(page)];
        return {extent, entry.colors.read(), entry.materials.read(), entry.states.read()};
    }

private:
    friend class model;
    friend class model_store;
    friend class model_owner;
    friend class model_edit;
    friend class model_snapshot;
    friend class model_draft;
    friend class voxel_content;
    friend struct detail::model_view_access;

    model_view(
        const voxel_content& content, uint64 revision
    )
        : content_{&content}, revision_{revision} {}
    explicit model_view(
        const detail::draft_volume& draft
    )
        : draft_{&draft} {}

    const voxel_content* content_      = nullptr;
    const detail::draft_volume* draft_ = nullptr;
    uint64 revision_                   = 0;
};

[[nodiscard]] auto build_occupancy(model_view view, voxel_occupancy& out) -> bool;
[[nodiscard]] auto build_rows_page_by_page(model_view view, voxel_occupancy& out) -> bool;
auto build_bit_rows(model_view view, std::span<uint32> out) -> void;
[[nodiscard]] auto build_x_rows(
    model_view view, voxel_occupancy& out, int32 px0, int32 px1, int32 pz0, int32 pz1
) -> bool;
[[nodiscard]] auto extract_face(model_view view, spatial::cube::face face, face_occupancy& out)
    -> bool;
auto collect_emitters(
    model_view view, const material_levels& emission_of_material, std::vector<emitting_voxel>& out
) -> void;
[[nodiscard]] auto build_rows_of(
    model_view view,
    voxel_occupancy& out,
    const material_set& wanted,
    const material_set& extra                   = {},
    std::shared_ptr<voxel_occupancy>* extra_out = nullptr
) -> bool;
[[nodiscard]] auto extract_face(
    model_view view,
    spatial::cube::face face,
    face_occupancy& out,
    const material_set& wanted,
    face_occupancy& wanted_out,
    const material_set& extra = {},
    face_occupancy* extra_out = nullptr
) -> bool;
[[nodiscard]] inline auto build_x_rows(
    model_view view, voxel_occupancy& out
) -> bool {
    return build_x_rows(
        view,
        out,
        0,
        voxel_occupancy::side / voxel_page_size,
        0,
        voxel_occupancy::side / voxel_page_size
    );
}
[[nodiscard]] auto scan_fill(model_view view) -> model_fill;
}  // namespace vw::content

namespace vw::content::detail {
struct model_view_access {
    static auto published(
        model_view view
    ) -> const voxel_content* {
        return view.content_;
    }
    static auto has_materials(
        model_view view
    ) -> bool {
        if (view.content_)
            return !view.content_->materials_.blank();
        return std::ranges::any_of(view.draft_->pages, [](const auto& page) {
            return page.materials.dense || page.materials.uniform != material_id{};
        });
    }
};
}  // namespace vw::content::detail
