export module vw.core:fs;

import std;
import :types;

export namespace vw::fs {

enum class file_operation : uint8 {
    open,
    read,
    write,
    seek,
    flush,
    close,
    status,
    read_directory,
    create_directory,
    copy,
    rename,
    remove,
    replace
};

enum class write_mode : uint8 { overwrite, append, create_new, replace };

struct file_error {
    std::filesystem::path path;
    file_operation operation;
    std::error_code code;
    std::optional<std::filesystem::path> destination = std::nullopt;

    [[nodiscard]] auto describe() const -> std::string;
};

class file_reader final {
public:
    [[nodiscard]] static auto open(const std::filesystem::path& path)
        -> std::expected<file_reader, file_error>;

    ~file_reader();
    file_reader(const file_reader&)                    = delete;
    auto operator=(const file_reader&) -> file_reader& = delete;
    file_reader(file_reader&& other) noexcept;
    auto operator=(file_reader&& other) noexcept -> file_reader&;

    [[nodiscard]] auto read(std::span<uint8> destination) -> std::expected<uint64, file_error>;
    [[nodiscard]] auto read(std::span<char> destination) -> std::expected<uint64, file_error>;
    [[nodiscard]] auto seek(uint64 offset) -> std::expected<void, file_error>;
    [[nodiscard]] auto position() const -> std::expected<uint64, file_error>;
    [[nodiscard]] auto size() const -> std::expected<uint64, file_error>;
    [[nodiscard]] auto close() -> std::expected<void, file_error>;

private:
    file_reader(std::filesystem::path path, int64 handle);
    auto close_() noexcept -> void;

    std::filesystem::path path_;
    int64 handle_ = -1;
    std::error_code close_error_;
};

class file_writer final {
public:
    [[nodiscard]] static auto open(
        const std::filesystem::path& path, write_mode mode = write_mode::overwrite
    ) -> std::expected<file_writer, file_error>;

    ~file_writer();
    file_writer(const file_writer&)                    = delete;
    auto operator=(const file_writer&) -> file_writer& = delete;
    file_writer(file_writer&& other) noexcept;
    auto operator=(file_writer&& other) noexcept -> file_writer&;

    [[nodiscard]] auto write(std::span<const uint8> bytes) -> std::expected<void, file_error>;
    [[nodiscard]] auto write_text(std::string_view text) -> std::expected<void, file_error>;
    [[nodiscard]] auto flush() -> std::expected<void, file_error>;
    [[nodiscard]] auto close() -> std::expected<void, file_error>;

private:
    file_writer(
        std::filesystem::path path,
        int64 handle,
        std::filesystem::path pending = {},
        bool append                   = false
    );
    auto close_() noexcept -> void;
    [[nodiscard]] auto result_() const -> std::expected<void, file_error>;

    std::filesystem::path path_;
    std::filesystem::path pending_;
    int64 handle_ = -1;
    std::error_code error_;
    file_operation error_operation_ = file_operation::write;
    bool append_                    = false;
};

[[nodiscard]] auto read_text(
    const std::filesystem::path& path, std::optional<uint64> max_bytes = std::nullopt
) -> std::expected<std::string, file_error>;

[[nodiscard]] auto read_bytes(
    const std::filesystem::path& path, std::optional<uint64> max_bytes = std::nullopt
) -> std::expected<std::vector<uint8>, file_error>;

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

struct directory_entry {
    std::filesystem::path path;
    std::filesystem::file_type type;
};

[[nodiscard]] auto read_directory(const std::filesystem::path& path)
    -> std::expected<std::vector<directory_entry>, file_error>;
[[nodiscard]] auto create_directory(const std::filesystem::path& path)
    -> std::expected<bool, file_error>;
[[nodiscard]] auto exists(const std::filesystem::path& path) -> std::expected<bool, file_error>;
[[nodiscard]] auto status(const std::filesystem::path& path)
    -> std::expected<std::filesystem::file_status, file_error>;
[[nodiscard]] auto file_size(const std::filesystem::path& path)
    -> std::expected<uint64, file_error>;
[[nodiscard]] auto copy_file(
    const std::filesystem::path& source, const std::filesystem::path& destination
) -> std::expected<void, file_error>;
[[nodiscard]] auto rename(
    const std::filesystem::path& source, const std::filesystem::path& destination
) -> std::expected<void, file_error>;
[[nodiscard]] auto remove(const std::filesystem::path& path) -> std::expected<bool, file_error>;

}  // namespace vw::fs
