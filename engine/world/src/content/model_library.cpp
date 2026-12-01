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
    model_store& store,
    const voxel_catalog& catalog,
    std::filesystem::path root,
    model_library_mode mode
)
    : catalog_(&catalog)
    , root_(std::move(root))
    , mode_(mode)
    , store_(store)
    , scope_(std::move(store_.create_scope().value())) {}

auto model_library::load(
    const asset_ref& ref
) -> std::expected<model, load_error> {
    if (const auto cached = find(ref); cached.valid())
        return cached;
    auto draft = load_content(ref);
    if (!draft)
        return std::unexpected(draft.error());
    auto published = adopt(ref, std::move(*draft));
    if (!published)
        return std::unexpected(load_error::parse_error);
    return *published;
}

auto model_library::save(
    const asset_ref& ref, model_view volume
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
    const asset_ref& ref, model_draft&& draft
) -> std::expected<model, model_error> {
    if (ref.empty())
        return std::unexpected(model_error::invalid_handle);
    auto published = store_.publish_static(scope_, std::move(draft));
    if (published)
        loaded_.insert_or_assign(ref, *published);
    return published;
}

auto model_library::forget(
    const asset_ref& ref
) -> void {
    loaded_.erase(ref);
}

auto model_library::clear_resources() -> void {
    loaded_.clear();
    scope_.reset();
    scope_ = store_.create_scope().value();
}

auto model_library::find(
    const asset_ref& ref
) const -> model {
    const auto it = loaded_.find(ref);
    return it != loaded_.end() ? it->second : model{};
}

auto model_library::path_of(
    const asset_ref& ref
) const -> std::filesystem::path {
    return root_ / std::filesystem::path{ref.str()};
}

auto model_library::load_content(
    const asset_ref& ref
) -> std::expected<model_draft, load_error> {
    if (ref.empty())
        return std::unexpected(load_error::file_open_failed);
    voxm_deserializer deserializer{*catalog_};
    return deserializer.deserialize(path_of(ref));
}

}  // namespace vw::content
