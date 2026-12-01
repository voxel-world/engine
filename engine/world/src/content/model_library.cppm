export module vw.world.content:content.library;

import std;

import vw.core;
import :content.ref;
import :content.voxm;

export namespace vw::content {

enum class model_library_mode : uint8 { runtime_static, editor_document };

class model_library final {
public:
    using load_error = voxm_deserializer::error_type;
    using save_error = voxm_serializer::error_type;

    model_library(
        model_store& store,
        const voxel_catalog& catalog,
        std::filesystem::path root,
        model_library_mode mode = model_library_mode::runtime_static
    );

    [[nodiscard]] auto load(const asset_ref& ref) -> std::expected<model, load_error>;
    [[nodiscard]] auto save(const asset_ref& ref, model_view volume)
        -> std::expected<void, save_error>;
    [[nodiscard]] auto adopt(const asset_ref& ref, model_draft&& draft)
        -> std::expected<model, model_error>;
    [[nodiscard]] auto find(const asset_ref& ref) const -> model;

    [[nodiscard]] auto store() -> model_store& {
        return store_;
    }
    [[nodiscard]] auto mode() const -> model_library_mode {
        return mode_;
    }
    [[nodiscard]] auto load_content(const asset_ref& ref) -> std::expected<model_draft, load_error>;

    auto forget(const asset_ref& ref) -> void;
    auto clear_resources() -> void;

    [[nodiscard]] auto path_of(const asset_ref& ref) const -> std::filesystem::path;

    [[nodiscard]] auto root() const -> const std::filesystem::path& {
        return root_;
    }

private:
    const voxel_catalog* catalog_;
    std::filesystem::path root_;
    model_library_mode mode_;
    model_store& store_;
    model_scope scope_;
    std::unordered_map<asset_ref, model> loaded_;
};

}  // namespace vw::content
