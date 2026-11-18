export module vw.core:model.access;

import std;
import :types;
import :vector;
import :voxel;
import :voxel.catalog;
import :voxel.materials;
import :model.volume;
import :model.edit;
import :model.store;

namespace vw::content::detail {
struct model_resource_adapter;
struct model_snapshot_storage;
}  // namespace vw::content::detail

export namespace vw::content {

class model_resource;
class weak_model_resource;

class model_edit_access {
public:
    model_edit_access() = default;
    ~model_edit_access();
    model_edit_access(const model_edit_access&)                    = delete;
    auto operator=(const model_edit_access&) -> model_edit_access& = delete;
    model_edit_access(model_edit_access&& other) noexcept;
    auto operator=(model_edit_access&& other) noexcept -> model_edit_access&;
    auto set(vec3i at, matter value) -> model_edit_access&;
    auto set(
        int32 x, int32 y, int32 z, matter value
    ) -> model_edit_access& {
        return set({x, y, z}, value);
    }
    auto set_voxel(
        vec3i at, matter value
    ) -> model_edit_access& {
        return set(at, value);
    }
    auto set_voxel(
        int32 x, int32 y, int32 z, matter value
    ) -> model_edit_access& {
        return set({x, y, z}, value);
    }
    auto fill_page(vec3i page, matter value) -> model_edit_access&;
    auto fill_page(
        int32 x, int32 y, int32 z, matter value
    ) -> model_edit_access& {
        return fill_page({x, y, z}, value);
    }
    [[nodiscard]] auto valid() const -> bool;
    auto commit() -> std::expected<content_revision, model_error>;
    auto abort() -> void;
    auto fill(matter value) -> void;
    auto set_state(vec3i at, voxel_state value) -> void;
    auto set_state(int32 x, int32 y, int32 z, voxel_state value) -> void;
    auto set_pivot(vec3f pivot) -> void;
    auto compact_pages() -> uint32;
    auto clone_pages_from(const model_resource& source) -> void;
    auto apply(const voxel_batch& batch) -> model_edit_access&;
    auto close() -> void;
    auto mark_changed() -> void;

private:
    friend class model_resource;
    friend auto edit_model_resource(model_store&, dynamic_model_owner&)
        -> std::expected<model_edit_access, model_error>;
    explicit model_edit_access(model_edit_session session);
    explicit model_edit_access(std::shared_ptr<model> target);
    std::shared_ptr<model> target_;
    model_edit_session session_;
    std::optional<model_error> error_;
    bool touched_ = false;
};

class model_snapshot {
public:
    model_snapshot();
    ~model_snapshot();
    model_snapshot(const model_snapshot&)                    = delete;
    auto operator=(const model_snapshot&) -> model_snapshot& = delete;
    model_snapshot(model_snapshot&&) noexcept;
    auto operator=(model_snapshot&&) noexcept -> model_snapshot&;
    [[nodiscard]] inline auto valid() const -> bool {
        return target_ != nullptr || storage_ != nullptr;
    }
    [[nodiscard]] inline auto read() const -> content_read_view {
        return valid() ? view_ : content_read_view{};
    }
    [[nodiscard]] auto identity() const -> model_identity {
        return identity_;
    }

private:
    friend class model_resource;
    friend struct detail::model_resource_adapter;
    explicit model_snapshot(
        std::unique_ptr<detail::model_snapshot_storage> storage,
        model_identity identity,
        content_revision revision
    );
    explicit model_snapshot(std::unique_ptr<model> target, model_identity identity);
    std::unique_ptr<model> target_;
    std::unique_ptr<detail::model_snapshot_storage> storage_;
    model_identity identity_;
    content_read_view view_;
};

class model_resource {
public:
    model_resource() = default;
    [[nodiscard]] inline auto valid() const -> bool {
        return target_ != nullptr ||
            (lifetime_ != nullptr && publication_ != nullptr &&
             publication_->generation == reference_.generation && publication_->view.valid());
    }
    [[nodiscard]] explicit inline operator bool() const {
        return valid();
    }
    [[nodiscard]] inline auto read() const -> content_read_view {
        return target_ ? target_->read_view() : valid() ? publication_->view : content_read_view{};
    }
    [[nodiscard]] inline auto identity() const -> model_identity {
        return target_ ? target_->get_identity() :
            valid()    ? publication_->identity :
                         model_identity{};
    }
    [[nodiscard]] inline auto key() const -> uint64 {
        return target_ ? reinterpret_cast<uint64>(target_.get()) : valid() ? publication_->key : 0;
    }
    [[nodiscard]] auto legacy_model() const -> const std::shared_ptr<model>& {
        return target_;
    }
    [[nodiscard]] auto managed() const -> bool {
        return lifetime_ != nullptr;
    }
    [[nodiscard]] auto reference() const -> model_ref {
        return reference_;
    }
    [[nodiscard]] auto store() const -> model_store* {
        return lifetime_ ? lifetime_->store : nullptr;
    }
    [[nodiscard]] auto weak() const -> weak_model_resource;
    [[nodiscard]] auto snapshot() const -> model_snapshot;
    [[nodiscard]] auto edit() const -> model_edit_access;
    [[nodiscard]] static auto storage_inline_bytes() -> uint64;
    [[nodiscard]] auto operator==(const model_resource&) const -> bool = default;

private:
    friend struct detail::model_resource_adapter;
    friend class model_edit_access;
    friend class weak_model_resource;
    friend auto resource_from(model_store&, model_ref)
        -> std::expected<model_resource, model_error>;
    explicit model_resource(std::shared_ptr<model> target);
    model_resource(model_store& store, model_ref reference);
    std::shared_ptr<model_store_lifetime> lifetime_;
    model_ref reference_;
    model_publication* publication_ = nullptr;
    std::shared_ptr<model> target_;
};

class weak_model_resource {
public:
    weak_model_resource() = default;
    [[nodiscard]] auto lock() const -> model_resource;
    [[nodiscard]] auto expired() const -> bool;

private:
    friend class model_resource;
    explicit weak_model_resource(const std::shared_ptr<model>& target);
    std::weak_ptr<model> target_;
    std::weak_ptr<model_store_lifetime> lifetime_;
    model_ref reference_;
    model_publication* publication_ = nullptr;
};

[[nodiscard]] auto copy_model_content(model_store& store, content_read_view source)
    -> std::expected<model_builder, model_error>;
[[nodiscard]] auto resource_from(model_store& store, model_ref reference)
    -> std::expected<model_resource, model_error>;
[[nodiscard]] auto edit_model_resource(model_store& store, dynamic_model_owner& owner)
    -> std::expected<model_edit_access, model_error>;
[[nodiscard]] auto legacy_model_resource(std::shared_ptr<model> target) -> model_resource;
[[nodiscard]] auto create_model_resource(model_registry& registry, vec3i size) -> model_resource;
[[nodiscard]] auto create_model_resource(
    model_registry& registry, std::string_view name, vec3i size
) -> model_resource;
[[nodiscard]] auto create_model_resource(
    model_identity_pool& identities, page_pool& pages, vec3i size, int32 units = 1
) -> model_resource;
[[nodiscard]] auto create_model_resource(
    model_registry& registry, vec3i size, std::string_view name
) -> model_resource;
[[nodiscard]] auto find_model_resource(const model_registry& registry, std::string_view name)
    -> model_resource;
[[nodiscard]] auto clone_model_resource(const model_resource& source, model_registry& registry)
    -> model_resource;
[[nodiscard]] auto occupied_bounds(const model_resource& source) -> std::optional<voxel_bounds>;
[[nodiscard]] auto trimmed(const model_resource& source, model_registry& registry)
    -> model_resource;
[[nodiscard]] auto reoriented(
    const model_resource& source, const voxel_orientation& how, model_registry& registry
) -> model_resource;
[[nodiscard]] auto copied(const model_resource& source, const voxel_bounds& region) -> voxel_clip;
[[nodiscard]] auto erased(
    const model_resource& source, const voxel_bounds& region, model_registry& registry
) -> model_resource;
[[nodiscard]] auto filled(
    const model_resource& source,
    const voxel_bounds& region,
    matter value,
    fill_scope scope,
    model_registry& registry
) -> model_resource;
[[nodiscard]] auto paste_origin(const model_resource& target, const voxel_clip& clip) -> vec3i;
[[nodiscard]] auto pasted(
    const model_resource& target,
    const voxel_clip& clip,
    vec3i origin,
    paste_mode mode,
    model_registry& registry
) -> model_resource;
[[nodiscard]] auto edited(
    const model_resource& source, std::span<const voxel_edit> edits, model_registry& registry
) -> model_resource;
[[nodiscard]] auto resized(
    const model_resource& source, vec3i grown_at_min, vec3i grown_at_max, model_registry& registry
) -> model_resource;

}  // namespace vw::content
