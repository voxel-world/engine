export module vw.core:model.store;

import std;
import :types;
import :vector;
import :spatial.cube;
import :voxel.colors;
import :voxel.catalog;
import :voxel.materials;
import :model.content;
import :model.identity;
import :model.materials;

namespace vw::content {
struct model_store_state;
struct model_version_root;
struct model_edit_state;
}  // namespace vw::content

namespace vw::content::detail {
struct model_resource_adapter;
}

export namespace vw::content {

enum class model_error : uint8 {
    immutable_model,
    invalid_extents,
    invalid_units,
    invalid_position,
    invalid_pivot,
    invalid_handle,
    stale_handle,
    wrong_store,
    busy_writer,
    closing,
    canceled,
    closed_session,
    data_loss,
};

using content_revision = uint64;

struct static_model_id {
    uint64 store_identity                                 = 0;
    uint32 slot                                           = std::numeric_limits<uint32>::max();
    uint64 generation                                     = 0;
    auto operator==(const static_model_id&) const -> bool = default;
};

struct dynamic_model_id {
    uint64 store_identity                                  = 0;
    uint32 slot                                            = std::numeric_limits<uint32>::max();
    uint64 generation                                      = 0;
    auto operator==(const dynamic_model_id&) const -> bool = default;
};

enum class model_kind : uint8 { static_asset, dynamic_instance };

struct model_ref {
    uint64 store_identity = 0;
    uint32 slot           = std::numeric_limits<uint32>::max();
    uint64 generation     = 0;
    model_kind kind       = model_kind::static_asset;

    model_ref() = default;
    model_ref(
        static_model_id id
    )
        : store_identity{id.store_identity}, slot{id.slot}, generation{id.generation} {}
    model_ref(
        dynamic_model_id id
    )
        : store_identity{id.store_identity}
        , slot{id.slot}
        , generation{id.generation}
        , kind{model_kind::dynamic_instance} {}
    auto operator==(const model_ref&) const -> bool = default;
};

class content_read_view {
public:
    content_read_view() = default;
    [[nodiscard]] inline auto valid() const -> bool {
        return content_ != nullptr;
    }
    [[nodiscard]] inline auto scan_fill() const -> model_fill {
        return content_->scan_fill();
    }
    [[nodiscard]] inline auto width() const -> int32 {
        return content_->width();
    }
    [[nodiscard]] inline auto height() const -> int32 {
        return content_->height();
    }
    [[nodiscard]] inline auto depth() const -> int32 {
        return content_->depth();
    }
    [[nodiscard]] inline auto pages_x() const -> int32 {
        return content_->pages_x();
    }
    [[nodiscard]] inline auto pages_y() const -> int32 {
        return content_->pages_y();
    }
    [[nodiscard]] inline auto pages_z() const -> int32 {
        return content_->pages_z();
    }
    [[nodiscard]] inline auto revision() const -> content_revision {
        return revision_;
    }
    [[nodiscard]] inline auto size() const -> vec3i {
        return content_->size();
    }
    [[nodiscard]] inline auto world_units_per_voxel() const -> int32 {
        return content_->world_units_per_voxel();
    }
    [[nodiscard]] inline auto pivot() const -> const vec3f& {
        return content_->pivot();
    }
    [[nodiscard]] inline auto get_voxel(
        vec3i position
    ) const -> voxel {
        return content_->get_voxel(position);
    }
    [[nodiscard]] inline auto get_color(
        vec3i position
    ) const -> color_id {
        return content_->get_color(position);
    }
    [[nodiscard]] inline auto get_material(
        vec3i position
    ) const -> material_id {
        return content_->get_material(position);
    }
    [[nodiscard]] inline auto get_state(
        vec3i position
    ) const -> voxel_state {
        return content_->get_state(position);
    }
    [[nodiscard]] inline auto read_color_page(
        vec3i page
    ) const -> voxel_channel_view<color_id> {
        return content_->read_color_page(page.x, page.y, page.z);
    }
    [[nodiscard]] inline auto read_material_page(
        vec3i page
    ) const -> voxel_channel_view<material_id> {
        return content_->read_material_page(page.x, page.y, page.z);
    }
    [[nodiscard]] inline auto read_state_page(
        vec3i page
    ) const -> voxel_channel_view<voxel_state> {
        return content_->read_state_page(page.x, page.y, page.z);
    }

    [[nodiscard]] inline auto is_empty(
        vec3i at
    ) const -> bool {
        return content_->is_empty(at);
    }
    [[nodiscard]] inline auto is_empty(
        int32 x, int32 y, int32 z
    ) const -> bool {
        return content_->is_empty(x, y, z);
    }
    [[nodiscard]] inline auto get_color(
        int32 x, int32 y, int32 z
    ) const -> color_id {
        return content_->get_color(x, y, z);
    }
    [[nodiscard]] inline auto get_voxel(
        int32 x, int32 y, int32 z
    ) const -> voxel {
        return content_->get_voxel(x, y, z);
    }
    [[nodiscard]] inline auto get_material(
        int32 x, int32 y, int32 z
    ) const -> material_id {
        return content_->get_material(x, y, z);
    }
    [[nodiscard]] inline auto get_state(
        int32 x, int32 y, int32 z
    ) const -> voxel_state {
        return content_->get_state(x, y, z);
    }
    [[nodiscard]] inline auto get_page_mode(
        int32 x, int32 y, int32 z
    ) const -> page_mode {
        return content_->get_page_mode(x, y, z);
    }
    [[nodiscard]] inline auto get_page_color(
        int32 x, int32 y, int32 z
    ) const -> color_id {
        return content_->get_page_color(x, y, z);
    }
    [[nodiscard]] inline auto get_page(
        int32 x, int32 y, int32 z
    ) const -> page_view {
        return content_->get_page(x, y, z);
    }
    [[nodiscard]] inline auto get_page_material(
        int32 x, int32 y, int32 z
    ) const -> std::optional<material_id> {
        return content_->get_page_material(x, y, z);
    }
    [[nodiscard]] inline auto get_page_state(
        int32 x, int32 y, int32 z
    ) const -> std::optional<voxel_state> {
        return content_->get_page_state(x, y, z);
    }
    [[nodiscard]] inline auto read_color_page(
        int32 x, int32 y, int32 z
    ) const -> voxel_channel_view<color_id> {
        return content_->read_color_page(x, y, z);
    }
    [[nodiscard]] inline auto read_material_page(
        int32 x, int32 y, int32 z
    ) const -> voxel_channel_view<material_id> {
        return content_->read_material_page(x, y, z);
    }
    [[nodiscard]] inline auto read_state_page(
        int32 x, int32 y, int32 z
    ) const -> voxel_channel_view<voxel_state> {
        return content_->read_state_page(x, y, z);
    }
    [[nodiscard]] inline auto memory() const -> voxel_content_memory {
        return content_->memory();
    }
    [[nodiscard]] inline auto page_count() const -> std::size_t {
        return content_->page_count();
    }
    [[nodiscard]] inline auto build_occupancy(
        voxel_occupancy& out
    ) const -> bool {
        return content_->build_occupancy(out);
    }
    [[nodiscard]] inline auto build_rows_page_by_page(
        voxel_occupancy& out
    ) const -> bool {
        return content_->build_rows_page_by_page(out);
    }
    [[nodiscard]] inline auto build_x_rows(
        voxel_occupancy& out
    ) const -> bool {
        return content_->build_x_rows(out);
    }
    [[nodiscard]] inline auto build_x_rows(
        voxel_occupancy& out, int32 x0, int32 x1, int32 z0, int32 z1
    ) const -> bool {
        return content_->build_x_rows(out, x0, x1, z0, z1);
    }
    auto build_bit_rows(
        std::span<uint32> out
    ) const -> void {
        content_->build_bit_rows(out);
    }
    [[nodiscard]] inline auto extract_face(
        spatial::cube::face face, face_occupancy& out
    ) const -> bool {
        return content_->extract_face(face, out);
    }
    [[nodiscard]] inline auto extract_face(
        spatial::cube::face face,
        face_occupancy& out,
        const material_set& wanted,
        face_occupancy& materials
    ) const -> bool {
        return content_->extract_face(face, out, wanted, materials);
    }
    [[nodiscard]] inline auto build_rows_of(
        voxel_occupancy& out, const material_set& wanted
    ) const -> bool {
        return content_->build_rows_of(out, wanted);
    }
    auto collect_emitters(
        const material_levels& levels, std::vector<emitting_voxel>& out
    ) const -> void {
        content_->collect_emitters(levels, out);
    }

private:
    friend class model_builder;
    friend class model_read_lease;
    friend struct model_store_state;
    friend class model_edit_session;
    friend class model_store;
    friend class model_resource;
    friend struct detail::model_resource_adapter;
    friend class model;
    friend class model_snapshot;
    content_read_view(
        const voxel_content* content, content_revision revision
    )
        : content_{content}, revision_{revision} {}
    const voxel_content* content_ = nullptr;
    content_revision revision_    = 0;
};

struct model_publication {
private:
    friend struct model_store_state;
    friend class model_store;
    friend class model_edit_session;
    friend class model_resource;
    friend class weak_model_resource;
    content_read_view view;
    model_identity identity;
    uint64 key        = 0;
    uint64 generation = 0;
};

class model_builder {
public:
    model_builder() = default;
    ~model_builder();
    model_builder(const model_builder&)                    = delete;
    auto operator=(const model_builder&) -> model_builder& = delete;
    model_builder(model_builder&& other) noexcept;
    auto operator=(model_builder&& other) noexcept -> model_builder&;
    [[nodiscard]] auto valid() const -> bool {
        return content_ != nullptr;
    }
    [[nodiscard]] auto size() const -> vec3i {
        return content_ ? content_->size() : vec3i{};
    }
    [[nodiscard]] auto read() const -> content_read_view {
        return content_ ? content_read_view{content_.get(), 0} : content_read_view{};
    }
    auto set_voxel(vec3i position, voxel value) -> std::expected<void, model_error>;
    auto set_state(vec3i position, voxel_state state) -> std::expected<void, model_error>;
    auto set_pivot(vec3f pivot) -> std::expected<void, model_error>;
    auto compact_pages() -> uint32 {
        return content_ ? content_->compact_pages() : 0;
    }
    auto fill(voxel value) -> std::expected<void, model_error>;

private:
    friend class model_store;
    friend struct detail::model_resource_adapter;
    model_builder(model_store_state* store, std::unique_ptr<voxel_content> content);
    auto reset_() -> void;
    model_store_state* store_ = nullptr;
    std::unique_ptr<voxel_content> content_;
};

class resource_scope {
public:
    resource_scope() = default;
    ~resource_scope();
    resource_scope(const resource_scope&)                    = delete;
    auto operator=(const resource_scope&) -> resource_scope& = delete;
    resource_scope(resource_scope&& other) noexcept;
    auto operator=(resource_scope&& other) noexcept -> resource_scope&;
    auto reset() -> void;
    [[nodiscard]] auto valid() const -> bool {
        return store_ != nullptr;
    }

private:
    friend class model_store;
    explicit resource_scope(model_store_state* store);
    model_store_state* store_ = nullptr;
    std::vector<static_model_id> models_;
};

class dynamic_model_owner {
public:
    dynamic_model_owner() = default;
    ~dynamic_model_owner();
    dynamic_model_owner(const dynamic_model_owner&)                    = delete;
    auto operator=(const dynamic_model_owner&) -> dynamic_model_owner& = delete;
    dynamic_model_owner(dynamic_model_owner&& other) noexcept;
    auto operator=(dynamic_model_owner&& other) noexcept -> dynamic_model_owner&;
    [[nodiscard]] auto id() const -> dynamic_model_id {
        return id_;
    }
    [[nodiscard]] auto reference() const -> model_ref {
        return model_ref{id_};
    }
    [[nodiscard]] auto valid() const -> bool {
        return store_ != nullptr;
    }
    auto reset() -> void;

private:
    friend class model_store;
    dynamic_model_owner(model_store_state* store, dynamic_model_id id);
    model_store_state* store_ = nullptr;
    dynamic_model_id id_{};
};

class model_read_lease {
public:
    model_read_lease() = default;
    ~model_read_lease();
    model_read_lease(const model_read_lease&)                    = delete;
    auto operator=(const model_read_lease&) -> model_read_lease& = delete;
    model_read_lease(model_read_lease&& other) noexcept;
    auto operator=(model_read_lease&& other) noexcept -> model_read_lease&;
    [[nodiscard]] auto view() const -> content_read_view;
    [[nodiscard]] auto retain() const -> std::expected<model_read_lease, model_error>;
    [[nodiscard]] auto valid() const -> bool {
        return root_ != nullptr;
    }
    auto reset() -> void;

private:
    friend class model_store;
    model_read_lease(model_store_state* store, model_version_root* root);
    model_store_state* store_ = nullptr;
    model_version_root* root_ = nullptr;
};

class model_edit_session {
public:
    model_edit_session();
    ~model_edit_session();
    model_edit_session(const model_edit_session&)                    = delete;
    auto operator=(const model_edit_session&) -> model_edit_session& = delete;
    model_edit_session(model_edit_session&& other) noexcept;
    auto operator=(model_edit_session&& other) noexcept -> model_edit_session&;
    auto set_voxel(vec3i position, voxel value) -> std::expected<void, model_error>;
    auto fill_page(vec3i page, voxel value) -> std::expected<void, model_error>;
    auto set_state(vec3i position, voxel_state state) -> std::expected<void, model_error>;
    auto set_pivot(vec3f pivot) -> std::expected<void, model_error>;
    auto fill(voxel value) -> std::expected<void, model_error>;
    [[nodiscard]] auto read() const -> content_read_view;
    auto commit() -> std::expected<content_revision, model_error>;
    auto abort() -> void;
    [[nodiscard]] auto valid() const -> bool {
        return state_ != nullptr;
    }
    [[nodiscard]] auto cow_copied_pages() const -> std::array<uint64, 3>;

private:
    friend class model_store;
    explicit model_edit_session(std::unique_ptr<model_edit_state> state);
    std::unique_ptr<model_edit_state> state_;
};

struct model_store_metrics {
    uint64 live_roots       = 0;
    uint64 peak_live_roots  = 0;
    uint64 published_models = 0;
    uint64 active_leases    = 0;
    uint64 active_sessions  = 0;
    uint64 active_builders  = 0;
    uint64 active_handles   = 0;
    uint64 commits          = 0;
    uint64 forks            = 0;
    uint64 deep_clones      = 0;
    std::array<uint64, 3> copied_pages{};
    std::array<uint64, 3> unique_dense_pages{};
    uint64 root_directory_bytes       = 0;
    uint64 color_pool_allocated_bytes = 0;
    uint64 color_pool_metadata_bytes  = 0;
    uint64 material_backing_bytes     = 0;
    uint64 state_backing_bytes        = 0;
    uint64 slot_metadata_bytes        = 0;
};

class model_store;

struct model_store_lifetime {
private:
    friend class model_store;
    friend class model_resource;
    friend class weak_model_resource;
    friend struct model_store_state;
    std::deque<model_publication> publications;
    model_store* store = nullptr;
};

class model_store {
public:
    model_store();
    explicit model_store(model_identity_pool& identities);
    ~model_store();
    model_store(const model_store&)                    = delete;
    auto operator=(const model_store&) -> model_store& = delete;
    model_store(model_store&&)                         = delete;
    auto operator=(model_store&&) -> model_store&      = delete;
    auto create_builder(vec3i extents, int32 world_units_per_voxel = 1)
        -> std::expected<model_builder, model_error>;
    auto create_scope() -> std::expected<resource_scope, model_error>;
    auto publish_static(model_builder&& builder, resource_scope& scope)
        -> std::expected<static_model_id, model_error>;
    auto create_dynamic(model_builder&& builder) -> std::expected<dynamic_model_owner, model_error>;
    auto acquire_read(model_ref ref) -> std::expected<model_read_lease, model_error>;
    auto validate_owner(const dynamic_model_owner& owner) const -> std::expected<void, model_error>;
    auto read(model_ref ref) const -> std::expected<content_read_view, model_error>;
    auto shares_identity_pool(const model_identity_pool& identities) const -> bool;
    auto compatibility_identity(model_ref ref) const -> model_identity;
    auto resource_key(model_ref ref) const -> uint64;
    auto begin_edit(dynamic_model_owner& owner) -> std::expected<model_edit_session, model_error>;
    auto commit(std::span<model_edit_session> edits) -> std::expected<void, model_error>;
    auto clone(model_ref ref) -> std::expected<model_builder, model_error>;
    auto fork(const model_read_lease& version) -> std::expected<model_builder, model_error>;
    auto restore(dynamic_model_owner& owner, const model_read_lease& version)
        -> std::expected<content_revision, model_error>;
    auto restore(dynamic_model_owner& owner, model_builder&& content)
        -> std::expected<content_revision, model_error>;
    auto resize_copy(model_ref ref, vec3i extents, vec3i destination_offset)
        -> std::expected<model_builder, model_error>;
    auto request_shutdown() -> void;
    [[nodiscard]] auto shutdown_ready() const -> bool;
    [[nodiscard]] auto identity() const -> uint64;
    [[nodiscard]] auto metrics() const -> model_store_metrics;

private:
    friend class model_resource;
    friend struct detail::model_resource_adapter;
    auto snapshot_pages() const -> std::shared_ptr<page_pool>;
    auto lifetime() const -> std::shared_ptr<model_store_lifetime>;
    auto publication(model_ref reference) const -> model_publication*;
    std::unique_ptr<model_store_state> state_;
    std::shared_ptr<model_store_lifetime> lifetime_;
};

}  // namespace vw::content
