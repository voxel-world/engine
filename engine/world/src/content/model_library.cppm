export module vw.world.content:content.library;

import std;

import vw.core;
import :voxel.materials;
import :voxel.catalog;
import :model;
import :content.ref;
import :content.voxm;

export namespace vw::content {

enum class model_library_mode : uint8 { runtime_static, editor_legacy, editor_document };

class model_library final {
public:
    using load_error = voxm_deserializer::error_type;
    using save_error = voxm_serializer::error_type;

    model_library(
        model_registry& registry,
        const voxel_registry& voxel_types,
        std::filesystem::path root,
        model_library_mode mode = model_library_mode::runtime_static
    );

    [[nodiscard]] auto load(const asset_ref& ref)
        -> std::expected<std::shared_ptr<model>, load_error>;

    [[nodiscard]] auto save(const asset_ref& ref, const model& volume)
        -> std::expected<void, save_error>;

    auto adopt(const asset_ref& ref, std::shared_ptr<model> volume) -> void;

    [[nodiscard]] auto store() -> model_store& {
        return store_;
    }
    [[nodiscard]] auto mode() const -> model_library_mode {
        return mode_;
    }
    [[nodiscard]] auto load_content(const asset_ref& ref)
        -> std::expected<model_builder, load_error>;
    [[nodiscard]] auto load_editable_resource(const asset_ref& ref)
        -> std::expected<model_resource, load_error>;
    [[nodiscard]] auto load_resource(const asset_ref& ref)
        -> std::expected<model_resource, load_error>;
    [[nodiscard]] auto load_static_resource(const asset_ref& ref)
        -> std::expected<model_resource, load_error>;
    [[nodiscard]] auto save_resource(const asset_ref& ref, const model_resource& volume)
        -> std::expected<void, save_error>;
    auto adopt_resource(const asset_ref& ref, model_resource volume) -> void;
    [[nodiscard]] auto find_resource(const asset_ref& ref) const -> model_resource;

    auto forget(const asset_ref& ref) -> void;
    auto clear_resources() -> void;

    [[nodiscard]] auto find(const asset_ref& ref) const -> std::shared_ptr<model>;

    [[nodiscard]] auto path_of(const asset_ref& ref) const -> std::filesystem::path;

    [[nodiscard]] auto root() const -> const std::filesystem::path& {
        return root_;
    }

    [[nodiscard]] auto registry() const -> model_registry& {
        return *registry_;
    }

private:
    model_registry* registry_;
    const voxel_registry* voxel_types_;
    std::filesystem::path root_;
    std::unordered_map<asset_ref, std::shared_ptr<model>> loaded_;
    model_library_mode mode_;
    model_store store_;
    resource_scope scope_;
    std::unordered_map<asset_ref, model_resource> static_loaded_;
};

}  // namespace vw::content
