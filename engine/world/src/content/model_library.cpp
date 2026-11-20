module vw.world.content;

import std;
import vw.core;

namespace vw::content {

namespace {
constexpr log::log_category lc_library{"model_library"};

auto ensure_directory(
    const std::filesystem::path& path
) -> std::expected<void, fs::file_error> {
    if (path.empty()) {
        return {};
    }
    const auto parent = path.parent_path();
    if (parent != path) {
        if (const auto created = ensure_directory(parent); !created) {
            return created;
        }
    }
    const auto created = fs::create_directory(path);
    if (!created) {
        return std::unexpected{created.error()};
    }
    return {};
}

}  // namespace

model_library::model_library(
    model_registry& registry,
    const voxel_catalog& catalog,
    std::filesystem::path root,
    model_library_mode mode
)
    : registry_(&registry)
    , catalog_(&catalog)
    , root_(std::move(root))
    , mode_(mode)
    , store_(registry.get_identity_pool())
    , scope_(std::move(store_.create_scope().value())) {}

auto model_library::load(
    const asset_ref& ref
) -> std::expected<std::shared_ptr<model>, load_error> {
    if (ref.empty()) {
        return std::unexpected(load_error::file_open_failed);
    }

    if (const auto it = loaded_.find(ref); it != loaded_.end()) {
        return it->second;
    }

    voxm_deserializer deserializer{*registry_, *catalog_};
    auto result = deserializer.deserialize(path_of(ref));
    if (!result.has_value()) {
        log::warn(lc_library, "failed to load model '{}'", ref.str());
        return std::unexpected(result.error());
    }

    loaded_[ref] = *result;
    return *result;
}

auto model_library::save(
    const asset_ref& ref, const model& volume
) -> std::expected<void, save_error> {
    const auto filepath = path_of(ref);

    const auto directory = ensure_directory(filepath.parent_path());
    if (!directory) {
        log::warn(lc_library, "{}", directory.error().describe());
        return std::unexpected(save_error::file_open_failed);
    }

    voxm_serializer serializer{volume};
    return serializer.serialize(filepath);
}

auto model_library::adopt(
    const asset_ref& ref, std::shared_ptr<model> volume
) -> void {
    if (ref.empty()) {
        return;
    }
    if (mode_ != model_library_mode::editor_legacy) {
        adopt_resource(ref, legacy_model_resource(volume));
        loaded_[ref] = std::move(volume);
        return;
    }
    loaded_[ref] = std::move(volume);
}

auto model_library::forget(
    const asset_ref& ref
) -> void {
    loaded_.erase(ref);
    static_loaded_.erase(ref);
}

auto model_library::clear_resources() -> void {
    loaded_.clear();
    static_loaded_.clear();
    scope_.reset();
    scope_ = store_.create_scope().value();
}

auto model_library::find(
    const asset_ref& ref
) const -> std::shared_ptr<model> {
    const auto it = loaded_.find(ref);
    return it != loaded_.end() ? it->second : nullptr;
}

auto model_library::path_of(
    const asset_ref& ref
) const -> std::filesystem::path {
    return root_ / std::filesystem::path{ref.str()};
}

auto model_library::load_content(
    const asset_ref& ref
) -> std::expected<model_builder, load_error> {
    if (ref.empty())
        return std::unexpected(load_error::file_open_failed);
    voxm_deserializer deserializer{*registry_, *catalog_};
    auto content = deserializer.deserialize(path_of(ref));
    if (!content)
        return std::unexpected(content.error());
    auto copied = copy_model_content(store_, (*content)->read_view());
    if (!copied)
        return std::unexpected(load_error::parse_error);
    return std::move(*copied);
}

auto model_library::load_editable_resource(
    const asset_ref& ref
) -> std::expected<model_resource, load_error> {
    auto result = load(ref);
    if (!result)
        return std::unexpected(result.error());
    return legacy_model_resource(*result);
}

auto model_library::load_resource(
    const asset_ref& ref
) -> std::expected<model_resource, load_error> {
    if (mode_ == model_library_mode::editor_legacy)
        return load_editable_resource(ref);
    return load_static_resource(ref);
}

auto model_library::load_static_resource(
    const asset_ref& ref
) -> std::expected<model_resource, load_error> {
    if (const auto found = static_loaded_.find(ref); found != static_loaded_.end())
        return found->second;
    auto content = load_content(ref);
    if (!content)
        return std::unexpected(content.error());
    auto id = store_.publish_static(std::move(*content), scope_);
    if (!id)
        return std::unexpected(load_error::parse_error);
    auto resource = resource_from(store_, model_ref{*id});
    if (!resource)
        return std::unexpected(load_error::parse_error);
    static_loaded_.insert_or_assign(ref, *resource);
    return *resource;
}

auto model_library::save_resource(
    const asset_ref& ref, const model_resource& volume
) -> std::expected<void, save_error> {
    if (!volume)
        return std::unexpected(save_error::file_open_failed);
    const auto filepath = path_of(ref);
    if (const auto directory = ensure_directory(filepath.parent_path()); !directory) {
        log::warn(lc_library, "{}", directory.error().describe());
        return std::unexpected(save_error::file_open_failed);
    }
    voxm_serializer serializer{volume.read()};
    return serializer.serialize(filepath);
}

auto model_library::adopt_resource(
    const asset_ref& ref, model_resource volume
) -> void {
    if (ref.empty())
        return;
    if (mode_ == model_library_mode::editor_legacy) {
        if (volume.managed())
            throw std::logic_error{"editor adoption requires editable legacy content"};
        adopt(ref, volume.legacy_model());
        return;
    }
    if (!volume) {
        static_loaded_.erase(ref);
        return;
    }
    auto content = copy_model_content(store_, volume.read());
    if (!content)
        throw std::logic_error{"invalid static model content"};
    auto id = store_.publish_static(std::move(*content), scope_);
    if (!id)
        throw std::logic_error{"static model publication failed"};
    static_loaded_.insert_or_assign(ref, resource_from(store_, model_ref{*id}).value());
}

auto model_library::find_resource(
    const asset_ref& ref
) const -> model_resource {
    if (mode_ == model_library_mode::editor_legacy)
        return legacy_model_resource(find(ref));
    const auto found = static_loaded_.find(ref);
    return found == static_loaded_.end() ? model_resource{} : found->second;
}

}  // namespace vw::content
