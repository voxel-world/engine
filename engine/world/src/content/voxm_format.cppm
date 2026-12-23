export module vw.world.content:content.voxm;

import std;

import vw.core;
import :content.version;

export namespace vw::content {

inline constexpr std::string_view voxm_file_version = "5.2";

enum class voxm_encoding : uint8 { rle };

class voxm_serializer final {
public:
    enum class error_type : uint8 { file_open_failed, write_failed };

    explicit voxm_serializer(model_view model);

    auto serialize(const std::filesystem::path& filepath) -> std::expected<void, error_type>;
    auto serialize(std::ostream& output) -> void;

private:
    model_view model_;
};

class voxm_deserializer final {
public:
    enum class error_type : uint8 {
        file_open_failed,
        parse_error,
        unsupported_version,
        unsupported_catalog
    };

    explicit voxm_deserializer(const voxel_catalog& catalog);

    auto deserialize(const std::filesystem::path& filepath)
        -> std::expected<model_draft, error_type>;

    auto deserialize(std::istream& input) -> std::expected<model_draft, error_type>;

private:
    auto process_comment_(std::istringstream& iss) -> void;
    auto process_encoding_(std::istringstream& iss) -> void;
    auto process_size_(std::istringstream& iss) -> void;
    auto process_units_(std::istringstream& iss) -> void;
    auto process_pivot_(std::istringstream& iss) -> void;
    auto process_run_(std::istringstream& iss) -> void;
    auto process_state_run_(std::istringstream& iss) -> void;
    auto process_catalog_(std::istringstream& iss) -> void;

    [[nodiscard]] auto ensure_model_() -> bool;

    const voxel_catalog* catalog_;

    std::optional<model_draft> model_;
    std::optional<error_type> error_;

    std::unordered_set<uint8> unknown_voxels_;

    vec3i size_{};
    vec3f pivot_{};
    int32 units_   = 1;
    bool has_size_ = false;
};

}  // namespace vw::content
