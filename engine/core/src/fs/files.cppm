export module vw.core:fs.files;

import std;
import :types;

export namespace vw::fs {

enum class file_operation : uint8 { open, read, write, close, replace };
enum class write_mode : uint8 { overwrite, replace };

struct file_error {
    std::filesystem::path path;
    file_operation operation;
    std::error_code code;
};

[[nodiscard]] auto describe(const file_error& error) -> std::string;

[[nodiscard]] auto read_text(const std::filesystem::path& path)
    -> std::expected<std::string, file_error>;

[[nodiscard]] auto read_bytes(const std::filesystem::path& path)
    -> std::expected<std::vector<uint8>, file_error>;

[[nodiscard]] auto write_text(
    const std::filesystem::path& path,
    std::string_view text,
    write_mode mode = write_mode::overwrite
) -> std::expected<void, file_error>;

[[nodiscard]] auto write_bytes(
    const std::filesystem::path& path,
    std::span<const uint8> bytes,
    write_mode mode = write_mode::overwrite
) -> std::expected<void, file_error>;

}  // namespace vw::fs
