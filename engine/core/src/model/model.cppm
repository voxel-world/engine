export module vw.core:model;

import std;
import :types;
import :vector;
import :spatial.cube;
import :voxel.colors;
import :voxel.catalog;
import :voxel.materials;
import :model.content;
import :model.pages;
import :model.materials;

namespace vw::content {
struct model_store_state;
struct model_version_root;
struct model_edit_state;
}  // namespace vw::content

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

using model_revision = uint64;

class model_draft;
struct model_diagnostics;

class model_id {
public:
    model_id()                                                      = default;
    auto operator<=>(const model_id&) const -> std::strong_ordering = default;

private:
    friend class model;
    friend class model_store;
    friend struct model_store_state;
    friend struct std::hash<model_id>;
    uint64 store_      = 0;
    uint64 generation_ = 0;
    uint32 slot_       = std::numeric_limits<uint32>::max();
    uint32 store_slot_ = std::numeric_limits<uint32>::max();
};

class model_scope {
public:
    model_scope() = default;
    ~model_scope();
    model_scope(const model_scope&)                    = delete;
    auto operator=(const model_scope&) -> model_scope& = delete;
    model_scope(model_scope&& other) noexcept;
    auto operator=(model_scope&& other) noexcept -> model_scope&;
    auto reset() -> void;
    [[nodiscard]] auto valid() const -> bool {
        return store_ != nullptr;
    }

private:
    friend class model_store;
    explicit model_scope(model_store_state* store);
    model_store_state* store_ = nullptr;
    std::vector<model_id> models_;
};

class model_snapshot {
public:
    model_snapshot() = default;
    ~model_snapshot();
    model_snapshot(const model_snapshot&)                    = delete;
    auto operator=(const model_snapshot&) -> model_snapshot& = delete;
    model_snapshot(model_snapshot&& other) noexcept;
    auto operator=(model_snapshot&& other) noexcept -> model_snapshot&;
    [[nodiscard]] auto read() const -> model_view;
    [[nodiscard]] auto retain() const -> std::expected<model_snapshot, model_error>;
    [[nodiscard]] auto valid() const -> bool {
        return root_ != nullptr;
    }
    auto reset() -> void;

private:
    friend class model_store;
    friend class model;
    model_snapshot(model_store_state* store, model_version_root* root);
    model_store_state* store_ = nullptr;
    model_version_root* root_ = nullptr;
};

class model_edit {
public:
    model_edit();
    ~model_edit();
    model_edit(const model_edit&)                    = delete;
    auto operator=(const model_edit&) -> model_edit& = delete;
    model_edit(model_edit&& other) noexcept;
    auto operator=(model_edit&& other) noexcept -> model_edit&;
    auto set_voxel(vec3i position, voxel value) -> std::expected<void, model_error>;
    auto fill_page(vec3i page, voxel value) -> std::expected<void, model_error>;
    auto set_state(vec3i position, voxel_state state) -> std::expected<void, model_error>;
    auto set_pivot(vec3f pivot) -> std::expected<void, model_error>;
    auto fill(voxel value) -> std::expected<void, model_error>;
    [[nodiscard]] auto read() const -> model_view;
    auto commit() -> std::expected<model_revision, model_error>;
    auto abort() -> void;
    [[nodiscard]] auto valid() const -> bool {
        return state_ != nullptr;
    }

private:
    friend class model_store;
    friend struct model_diagnostics;
    explicit model_edit(std::unique_ptr<model_edit_state> state);
    std::unique_ptr<model_edit_state> state_;
};

class model_store;

class model {
public:
    model() = default;
    auto operator==(
        const model& other
    ) const -> bool {
        return id() == other.id();
    }
    [[nodiscard]] auto id() const -> model_id {
        return id_;
    }
    [[nodiscard]] auto valid() const -> bool;
    [[nodiscard]] auto read() const -> std::expected<model_view, model_error>;
    [[nodiscard]] auto snapshot() const -> std::expected<model_snapshot, model_error>;

private:
    friend class model_store;
    friend class model_owner;
    explicit model(
        model_id id
    )
        : id_{id} {}
    [[nodiscard]] auto store_() const -> model_store*;
    model_id id_;
};
class model_owner {
public:
    model_owner() = default;
    ~model_owner();
    model_owner(const model_owner&)                    = delete;
    auto operator=(const model_owner&) -> model_owner& = delete;
    model_owner(model_owner&& other) noexcept;
    auto operator=(model_owner&& other) noexcept -> model_owner&;
    [[nodiscard]] auto valid() const -> bool {
        return store_ != nullptr;
    }
    [[nodiscard]] auto handle() const -> model;
    [[nodiscard]] auto edit() -> std::expected<model_edit, model_error>;
    auto replace(model_draft&& draft) -> std::expected<model_revision, model_error>;
    auto restore(const model_snapshot& version) -> std::expected<model_revision, model_error>;
    auto reset() -> void;

private:
    friend class model_store;
    model_owner(model_store_state* store, model_id id);
    model_store_state* store_ = nullptr;
    model_id id_{};
};

struct model_page_metrics {
    uint32 dense;
    uint32 free;
    uint32 capacity;
    uint64 highwater_bytes;
    uint64 allocated_bytes;
};

struct model_store_metrics {
    uint64 live_roots       = 0;
    uint64 peak_live_roots  = 0;
    uint64 published_models = 0;
    uint64 active_leases    = 0;
    uint64 active_sessions  = 0;
    uint64 active_handles   = 0;
    uint64 commits          = 0;
    uint64 forks            = 0;
    std::array<uint64, 3> copied_pages{};
    std::array<uint64, 3> unique_dense_pages{};
    uint64 root_directory_bytes       = 0;
    uint64 color_pool_allocated_bytes = 0;
    uint64 color_pool_metadata_bytes  = 0;
    uint64 material_backing_bytes     = 0;
    uint64 state_backing_bytes        = 0;
    uint64 slot_metadata_bytes        = 0;
};

struct model_diagnostics {
    [[nodiscard]] static auto inspect(const model_store& store) -> model_store_metrics;
    [[nodiscard]] static auto inspect(model handle)
        -> std::expected<voxel_content_memory, model_error>;
    [[nodiscard]] static auto pages(const model_store& store) -> model_page_metrics;
    [[nodiscard]] static auto copied_pages(const model_edit& edit) -> std::array<uint64, 3>;
};

class model_store {
public:
    model_store();

    ~model_store();
    model_store(const model_store&)                    = delete;
    auto operator=(const model_store&) -> model_store& = delete;
    model_store(model_store&&)                         = delete;
    auto operator=(model_store&&) -> model_store&      = delete;
    auto publish_static(model_scope& scope, model_draft&& draft)
        -> std::expected<model, model_error>;
    auto validate_static(model handle) const -> std::expected<void, model_error>;
    auto create_dynamic(const model_snapshot& version) -> std::expected<model_owner, model_error>;
    auto create_dynamic(model_draft&& draft) -> std::expected<model_owner, model_error>;
    auto create_scope() -> std::expected<model_scope, model_error>;
    auto validate_owner(const model_owner& owner) const -> std::expected<void, model_error>;
    auto commit(std::span<model_edit> edits) -> std::expected<void, model_error>;

private:
    friend class model;
    friend class model_owner;
    friend struct model_diagnostics;
    auto request_shutdown() -> void;
    auto begin_edit(model_owner& owner) -> std::expected<model_edit, model_error>;
    auto import_(model_draft&& draft) -> std::expected<std::unique_ptr<voxel_content>, model_error>;
    auto fork_(const model_snapshot& version)
        -> std::expected<std::unique_ptr<voxel_content>, model_error>;
    auto adopt_(std::unique_ptr<voxel_content> content) -> model_owner;
    auto replace_(model_owner& owner, std::unique_ptr<voxel_content> content)
        -> std::expected<model_revision, model_error>;
    std::unique_ptr<model_store_state> state_;
};

}  // namespace vw::content

export template <>
struct std::hash<vw::content::model_id> {
    auto operator()(
        const vw::content::model_id& id
    ) const noexcept -> std::size_t {
        auto value = id.store_;
        value ^= id.generation_ + 0x9e3779b97f4a7c15ULL + (value << 6) + (value >> 2);
        value ^= id.slot_ + 0x9e3779b97f4a7c15ULL + (value << 6) + (value >> 2);
        value = (value ^ (value >> 30)) * 0xbf58476d1ce4e5b9ULL;
        value = (value ^ (value >> 27)) * 0x94d049bb133111ebULL;
        return static_cast<std::size_t>(value ^ (value >> 31));
    }
};