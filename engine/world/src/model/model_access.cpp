module vw.world.content;

import std;
import vw.core;

namespace vw::content {
namespace detail {
struct model_snapshot_storage {
    model_identity_pool identities;
    std::shared_ptr<page_pool> pages;
    std::unique_ptr<model> target;
};
struct model_resource_adapter {
    static auto snapshot_pages(
        const model_resource& resource
    ) -> std::shared_ptr<page_pool> {
        return resource.store()->snapshot_pages();
    }
    static auto content(
        content_read_view source
    ) -> const voxel_content& {
        return *source.content_;
    }
    static auto copy(
        model_builder& target, content_read_view source
    ) -> void {
        target.content_->clone_pages_from(content(source));
        target.content_->set_pivot(source.pivot());
    }
    static auto wrap(
        std::shared_ptr<model> target
    ) -> model_resource {
        return model_resource{std::move(target)};
    }
    static auto raw(
        const model_resource& resource
    ) -> const model& {
        return *resource.target_;
    }
    static auto raw(
        const model_snapshot& snapshot
    ) -> const model& {
        return snapshot.target_ ? *snapshot.target_ : *snapshot.storage_->target;
    }
};
class readable_model {
public:
    explicit readable_model(
        const model_resource& source
    ) {
        if (source.managed()) {
            snapshot_ = source.snapshot();
            target_   = &model_resource_adapter::raw(snapshot_);
        } else
            target_ = &model_resource_adapter::raw(source);
    }
    auto get() const -> const model& {
        return *target_;
    }

private:
    model_snapshot snapshot_;
    const model* target_ = nullptr;
};
}  // namespace detail

model_resource::model_resource(
    std::shared_ptr<model> target
)
    : target_(std::move(target)) {}
model_resource::model_resource(
    model_store& store, model_ref reference
)
    : lifetime_{store.lifetime()}
    , reference_{reference}
    , publication_{store.publication(reference)} {}
auto model_resource::weak() const -> weak_model_resource {
    weak_model_resource result{target_};
    result.lifetime_    = lifetime_;
    result.reference_   = reference_;
    result.publication_ = publication_;
    return result;
}
auto model_resource::snapshot() const -> model_snapshot {
    if (target_)
        return model_snapshot{target_->snapshot(), identity()};
    const auto source = read();
    if (!source.valid())
        return {};
    auto storage    = std::make_unique<detail::model_snapshot_storage>();
    storage->pages  = detail::model_resource_adapter::snapshot_pages(*this);
    const auto size = source.size();
    storage->target = std::make_unique<model>(
        storage->identities, *storage->pages, size.x, size.y, size.z, source.world_units_per_voxel()
    );
    storage->target->content_.clone_pages_from(detail::model_resource_adapter::content(source));
    storage->target->content_.set_pivot(source.pivot());
    storage->target->content_.prepare_read();
    return model_snapshot{std::move(storage), identity(), source.revision()};
}
auto model_resource::edit() const -> model_edit_access {
    if (managed())
        throw std::logic_error{"managed model edits require its dynamic owner"};
    return model_edit_access{target_};
}
auto model_resource::storage_inline_bytes() -> uint64 {
    return sizeof(model);
}
weak_model_resource::weak_model_resource(
    const std::shared_ptr<model>& target
)
    : target_(target) {}
auto weak_model_resource::lock() const -> model_resource {
    if (auto target = target_.lock())
        return model_resource{std::move(target)};
    if (auto lifetime = lifetime_.lock(); lifetime && lifetime->store) {
        auto resource = resource_from(*lifetime->store, reference_);
        if (resource)
            return *resource;
    }
    return {};
}
auto weak_model_resource::expired() const -> bool {
    if (reference_.store_identity == 0)
        return target_.expired();
    auto lifetime = lifetime_.lock();
    return !lifetime || !publication_ || publication_->generation != reference_.generation ||
        !publication_->view.valid();
}
model_snapshot::model_snapshot(
    std::unique_ptr<model> target, model_identity identity
)
    : target_(std::move(target))
    , identity_(identity)
    , view_(
          target_ ? content_read_view{&target_->content(), identity.generation} :
                    content_read_view{}
      ) {}
model_snapshot::model_snapshot(
    std::unique_ptr<detail::model_snapshot_storage> storage,
    model_identity identity,
    content_revision revision
)
    : storage_(std::move(storage))
    , identity_(identity)
    , view_(
          storage_ ? content_read_view{&storage_->target->content(), revision} : content_read_view{}
      ) {}
model_snapshot::model_snapshot()                                             = default;
model_snapshot::~model_snapshot()                                            = default;
model_snapshot::model_snapshot(model_snapshot&&) noexcept                    = default;
auto model_snapshot::operator=(model_snapshot&&) noexcept -> model_snapshot& = default;
model_edit_access::model_edit_access(
    std::shared_ptr<model> target
)
    : target_(std::move(target)) {}
model_edit_access::model_edit_access(
    model_edit_session session
)
    : session_(std::move(session)) {}
model_edit_access::~model_edit_access() {
    if (session_.valid())
        abort();
    else
        close();
}
model_edit_access::model_edit_access(
    model_edit_access&& other
) noexcept
    : target_(std::move(other.target_))
    , session_(std::move(other.session_))
    , error_(std::exchange(other.error_, {}))
    , touched_(std::exchange(other.touched_, false)) {}
auto model_edit_access::operator=(
    model_edit_access&& other
) noexcept -> model_edit_access& {
    if (this != &other) {
        if (session_.valid())
            abort();
        else
            close();
        target_  = std::move(other.target_);
        session_ = std::move(other.session_);
        error_   = std::exchange(other.error_, {});
        touched_ = std::exchange(other.touched_, false);
    }
    return *this;
}
auto model_edit_access::valid() const -> bool {
    return target_ || session_.valid();
}
auto model_edit_access::set(
    vec3i at, matter value
) -> model_edit_access& {
    if (target_) {
        target_->set_voxel_raw_(at.x, at.y, at.z, value);
        touched_ = true;
    } else if (session_.valid()) {
        auto result = session_.set_voxel(at, value);
        if (!result && !error_)
            error_ = result.error();
    }
    return *this;
}
auto model_edit_access::fill_page(
    vec3i page, matter value
) -> model_edit_access& {
    if (target_) {
        target_->fill_page_raw_(page.x, page.y, page.z, value);
        touched_ = true;
    } else if (session_.valid()) {
        auto result = session_.fill_page(page, value);
        if (!result && !error_)
            error_ = result.error();
    }
    return *this;
}
auto model_edit_access::fill(
    matter value
) -> void {
    if (target_)
        target_->fill(value);
    else if (session_.valid()) {
        auto result = session_.fill(value);
        if (!result && !error_)
            error_ = result.error();
    }
}
auto model_edit_access::set_state(
    vec3i at, voxel_state value
) -> void {
    if (target_)
        target_->set_state(at, value);
    else if (session_.valid()) {
        auto result = session_.set_state(at, value);
        if (!result && !error_)
            error_ = result.error();
    }
}
auto model_edit_access::set_state(
    int32 x, int32 y, int32 z, voxel_state value
) -> void {
    set_state({x, y, z}, value);
}
auto model_edit_access::set_pivot(
    vec3f pivot
) -> void {
    if (target_)
        target_->set_pivot(pivot);
    else if (session_.valid()) {
        auto result = session_.set_pivot(pivot);
        if (!result && !error_)
            error_ = result.error();
    }
}
auto model_edit_access::compact_pages() -> uint32 {
    return target_ ? target_->compact_pages() : 0;
}
auto model_edit_access::clone_pages_from(
    const model_resource& source
) -> void {
    if (target_ && source.target_) {
        target_->clone_pages_from(*source.target_);
        return;
    }
    if (!source)
        return;
    const auto read = source.read();
    fill(matter{});
    for (int32 z = 0; z < read.depth(); ++z)
        for (int32 y = 0; y < read.height(); ++y)
            for (int32 x = 0; x < read.width(); ++x) {
                set(x, y, z, read.get_matter(x, y, z));
                set_state(x, y, z, read.get_state(x, y, z));
            }
}
auto model_edit_access::apply(
    const voxel_batch& batch
) -> model_edit_access& {
    for (const auto& item : batch.edits_) {
        if (item.kind == voxel_batch::edit_kind::voxel)
            set(item.at, item.value);
        else
            fill_page(item.at, item.value);
    }
    return *this;
}
auto model_edit_access::commit() -> std::expected<content_revision, model_error> {
    if (error_) {
        const auto error = *error_;
        abort();
        return std::unexpected(error);
    }
    if (session_.valid())
        return session_.commit();
    if (!target_)
        return std::unexpected(model_error::closed_session);
    if (touched_)
        target_->invalidate();
    const auto revision = target_->get_identity().generation;
    touched_            = false;
    target_.reset();
    return revision;
}
auto model_edit_access::close() -> void {
    if (valid())
        static_cast<void>(commit());
}
auto model_edit_access::abort() -> void {
    session_.abort();
    if (target_ && touched_)
        target_->invalidate();
    target_.reset();
    touched_ = false;
    error_.reset();
}
auto copy_model_content(
    model_store& store, content_read_view source
) -> std::expected<model_builder, model_error> {
    if (!source.valid())
        return std::unexpected(model_error::invalid_handle);
    auto builder = store.create_builder(source.size(), source.world_units_per_voxel());
    if (!builder)
        return std::unexpected(builder.error());
    detail::model_resource_adapter::copy(*builder, source);
    return std::move(*builder);
}

auto resource_from(
    model_store& store, model_ref reference
) -> std::expected<model_resource, model_error> {
    auto read = store.read(reference);
    if (!read)
        return std::unexpected(read.error());
    return model_resource{store, reference};
}
auto edit_model_resource(
    model_store& store, dynamic_model_owner& owner
) -> std::expected<model_edit_access, model_error> {
    auto session = store.begin_edit(owner);
    if (!session)
        return std::unexpected(session.error());
    return model_edit_access{std::move(*session)};
}

auto legacy_model_resource(
    std::shared_ptr<model> target
) -> model_resource {
    return detail::model_resource_adapter::wrap(std::move(target));
}
auto create_model_resource(
    model_registry& registry, vec3i size
) -> model_resource {
    return legacy_model_resource(registry.create_unnamed(size));
}
auto create_model_resource(
    model_registry& registry, std::string_view name, vec3i size
) -> model_resource {
    return legacy_model_resource(registry.create(name, size));
}
auto create_model_resource(
    model_registry& registry, vec3i size, std::string_view name
) -> model_resource {
    return create_model_resource(registry, name, size);
}
auto create_model_resource(
    model_identity_pool& identities, page_pool& pages, vec3i size, int32 units
) -> model_resource {
    return legacy_model_resource(
        std::make_shared<model>(identities, pages, size.x, size.y, size.z, units)
    );
}
auto find_model_resource(
    const model_registry& registry, std::string_view name
) -> model_resource {
    return legacy_model_resource(registry.has(name) ? registry.get(name) : nullptr);
}
auto clone_model_resource(
    const model_resource& source, model_registry& registry
) -> model_resource {
    if (!source)
        return {};
    auto result = create_model_resource(
        registry.get_identity_pool(),
        registry.get_page_pool(),
        source.read().size(),
        source.read().world_units_per_voxel()
    );
    auto edit = result.edit();
    edit.clone_pages_from(source);
    edit.set_pivot(source.read().pivot());
    return result;
}
auto occupied_bounds(
    const model_resource& source
) -> std::optional<voxel_bounds> {
    return source ? occupied_bounds(source.read()) : std::nullopt;
}
auto trimmed(
    const model_resource& source, model_registry& registry
) -> model_resource {
    return source ?
        legacy_model_resource(trimmed(detail::readable_model{source}.get(), registry)) :
        model_resource{};
}
auto reoriented(
    const model_resource& source, const voxel_orientation& how, model_registry& registry
) -> model_resource {
    return source ?
        legacy_model_resource(reoriented(detail::readable_model{source}.get(), how, registry)) :
        model_resource{};
}
auto copied(
    const model_resource& source, const voxel_bounds& region
) -> voxel_clip {
    return source ? copied(detail::readable_model{source}.get(), region) : voxel_clip{};
}
auto erased(
    const model_resource& source, const voxel_bounds& region, model_registry& registry
) -> model_resource {
    return source ?
        legacy_model_resource(erased(detail::readable_model{source}.get(), region, registry)) :
        model_resource{};
}
auto filled(
    const model_resource& source,
    const voxel_bounds& region,
    matter value,
    fill_scope scope,
    model_registry& registry
) -> model_resource {
    return source ?
        legacy_model_resource(
            filled(detail::readable_model{source}.get(), region, value, scope, registry)
        ) :
        model_resource{};
}
auto paste_origin(
    const model_resource& target, const voxel_clip& clip
) -> vec3i {
    return target ? paste_origin(detail::readable_model{target}.get(), clip) : vec3i{};
}
auto pasted(
    const model_resource& target,
    const voxel_clip& clip,
    vec3i origin,
    paste_mode mode,
    model_registry& registry
) -> model_resource {
    return target ?
        legacy_model_resource(
            pasted(detail::readable_model{target}.get(), clip, origin, mode, registry)
        ) :
        model_resource{};
}
auto edited(
    const model_resource& source, std::span<const voxel_edit> edits, model_registry& registry
) -> model_resource {
    return source ?
        legacy_model_resource(edited(detail::readable_model{source}.get(), edits, registry)) :
        model_resource{};
}
auto resized(
    const model_resource& source, vec3i low, vec3i high, model_registry& registry
) -> model_resource {
    return source ?
        legacy_model_resource(resized(detail::readable_model{source}.get(), low, high, registry)) :
        model_resource{};
}

auto model_edit_access::mark_changed() -> void {
    if (target_)
        target_->mark_changed();
}

}  // namespace vw::content
