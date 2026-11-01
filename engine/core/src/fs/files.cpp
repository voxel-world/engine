module;

#ifdef _WIN32
#define NOMINMAX
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#else
#include <fcntl.h>
#include <unistd.h>

#include <cerrno>
#endif

module vw.core;

import std;

namespace vw::fs {
namespace {

#ifdef _WIN32
using native_handle = HANDLE;
#else
using native_handle = int32;
#endif

constexpr std::size_t transfer_size = 65536;

auto last_error() -> std::error_code {
#ifdef _WIN32
    return {static_cast<int32>(GetLastError()), std::system_category()};
#else
    return {errno, std::generic_category()};
#endif
}

auto valid_path(
    const std::filesystem::path& path
) -> bool {
    return !path.empty() &&
        path.native().find(std::filesystem::path::value_type{}) ==
        std::filesystem::path::string_type::npos;
}

auto open_native(
    const std::filesystem::path& path, bool writing, bool exclusive
) -> std::expected<native_handle, std::error_code> {
#ifdef _WIN32
    const native_handle handle = CreateFileW(
        path.c_str(),
        writing ? GENERIC_WRITE : GENERIC_READ,
        FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
        nullptr,
        writing ? (exclusive ? CREATE_NEW : CREATE_ALWAYS) : OPEN_EXISTING,
        FILE_ATTRIBUTE_NORMAL,
        nullptr
    );
    if (handle == INVALID_HANDLE_VALUE) {
        return std::unexpected{last_error()};
    }
#else
    const int32 flags = writing ? (O_WRONLY | O_CREAT | (exclusive ? O_EXCL : O_TRUNC)) : O_RDONLY;
    native_handle handle;
    do {
        handle = ::open(path.c_str(), flags | O_CLOEXEC, 0666);
    } while (handle < 0 && errno == EINTR);
    if (handle < 0) {
        return std::unexpected{last_error()};
    }
#endif
    return handle;
}

auto close_native(
    native_handle handle
) -> std::error_code {
#ifdef _WIN32
    if (!CloseHandle(handle)) {
#else
    if (::close(handle) != 0) {
#endif
        return last_error();
    }
    return {};
}

class opened_file final {
public:
    explicit opened_file(
        native_handle handle
    )
        : handle_(handle) {}
    ~opened_file() {
        if (open_) {
            static_cast<void>(close_native(handle_));
        }
    }
    opened_file(const opened_file&)                    = delete;
    auto operator=(const opened_file&) -> opened_file& = delete;

    auto close() -> std::error_code {
        open_ = false;
        return close_native(handle_);
    }

private:
    native_handle handle_;
    bool open_ = true;
};

auto transfer_read(
    native_handle handle, std::span<uint8> bytes
) -> std::expected<std::size_t, std::error_code> {
#ifdef _WIN32
    DWORD count{};
    if (!ReadFile(handle, bytes.data(), static_cast<DWORD>(bytes.size()), &count, nullptr)) {
        return std::unexpected{last_error()};
    }
#else
    ssize_t count;
    do {
        count = ::read(handle, bytes.data(), bytes.size());
    } while (count < 0 && errno == EINTR);
    if (count < 0) {
        return std::unexpected{last_error()};
    }
#endif
    return static_cast<std::size_t>(count);
}

auto transfer_write(
    native_handle handle, std::span<const uint8> bytes
) -> std::expected<std::size_t, std::error_code> {
#ifdef _WIN32
    DWORD count{};
    if (!WriteFile(handle, bytes.data(), static_cast<DWORD>(bytes.size()), &count, nullptr)) {
        return std::unexpected{last_error()};
    }
#else
    ssize_t count;
    do {
        count = ::write(handle, bytes.data(), bytes.size());
    } while (count < 0 && errno == EINTR);
    if (count < 0) {
        return std::unexpected{last_error()};
    }
#endif
    return static_cast<std::size_t>(count);
}

auto replace_native(
    const std::filesystem::path& from, const std::filesystem::path& to
) -> std::error_code {
#ifdef _WIN32
    if (!MoveFileExW(from.c_str(), to.c_str(), MOVEFILE_REPLACE_EXISTING)) {
        return last_error();
    }
    return {};
#else
    std::error_code error;
    std::filesystem::rename(from, to, error);
    return error;
#endif
}

class temporary_file final {
public:
    explicit temporary_file(
        std::filesystem::path path
    )
        : path_(std::move(path)) {}
    ~temporary_file() {
        if (!path_.empty()) {
            std::error_code ignored;
            std::filesystem::remove(path_, ignored);
        }
    }
    temporary_file(const temporary_file&)                    = delete;
    auto operator=(const temporary_file&) -> temporary_file& = delete;

    auto released() -> void {
        path_.clear();
    }

private:
    std::filesystem::path path_;
};

auto temporary_path(
    const std::filesystem::path& path
) -> std::filesystem::path {
    static std::atomic<uint64> sequence{};
#ifdef _WIN32
    const uint64 process = GetCurrentProcessId();
#else
    const uint64 process = static_cast<uint64>(::getpid());
#endif
    return path.parent_path() /
        std::filesystem::path{
            std::format(".vw-{}-{}.tmp", process, sequence.fetch_add(1, std::memory_order_relaxed))
        };
}

template <typename Buffer>
auto read_all(
    const std::filesystem::path& path
) -> std::expected<Buffer, file_error> {
    if (!valid_path(path)) {
        return std::unexpected{file_error{
            path, file_operation::open, std::make_error_code(std::errc::invalid_argument)
        }};
    }
    const auto handle = open_native(path, false, false);
    if (!handle) {
        return std::unexpected{file_error{path, file_operation::open, handle.error()}};
    }
    opened_file file{*handle};
    Buffer result;
    std::array<uint8, transfer_size> buffer;
    for (;;) {
        const auto count = transfer_read(*handle, buffer);
        if (!count) {
            return std::unexpected{file_error{path, file_operation::read, count.error()}};
        }
        if (*count == 0) {
            break;
        }
        if (*count > result.max_size() - result.size()) {
            return std::unexpected{file_error{
                path, file_operation::read, std::make_error_code(std::errc::file_too_large)
            }};
        }
        const auto previous_size = result.size();
        result.resize(previous_size + *count);
        std::memcpy(result.data() + previous_size, buffer.data(), *count);
    }
    if (const auto error = file.close()) {
        return std::unexpected{file_error{path, file_operation::close, error}};
    }
    return result;
}

auto write_all(
    const std::filesystem::path& path, native_handle handle, std::span<const uint8> bytes
) -> std::expected<void, file_error> {
    opened_file file{handle};
    while (!bytes.empty()) {
        const auto count =
            transfer_write(handle, bytes.first(std::min(bytes.size(), transfer_size)));
        if (!count || *count == 0) {
            return std::unexpected{file_error{
                path,
                file_operation::write,
                count ? std::make_error_code(std::errc::io_error) : count.error()
            }};
        }
        bytes = bytes.subspan(*count);
    }
    if (const auto error = file.close()) {
        return std::unexpected{file_error{path, file_operation::close, error}};
    }
    return {};
}

}  // namespace

auto describe(
    const file_error& error
) -> std::string {
    std::string_view operation;
    switch (error.operation) {
        case file_operation::open:
            operation = "open";
            break;
        case file_operation::read:
            operation = "read";
            break;
        case file_operation::write:
            operation = "write";
            break;
        case file_operation::close:
            operation = "close";
            break;
        case file_operation::replace:
            operation = "replace";
            break;
    }
    const auto utf8_path = error.path.generic_u8string();
    const std::string_view path_text{
        reinterpret_cast<const char*>(utf8_path.data()), utf8_path.size()
    };
    return std::format("{}: cannot {}: {}", path_text, operation, error.code.message());
}

auto read_text(
    const std::filesystem::path& path
) -> std::expected<std::string, file_error> {
    return read_all<std::string>(path);
}

auto read_bytes(
    const std::filesystem::path& path
) -> std::expected<std::vector<uint8>, file_error> {
    return read_all<std::vector<uint8>>(path);
}

auto write_text(
    const std::filesystem::path& path, std::string_view text, write_mode mode
) -> std::expected<void, file_error> {
    return write_bytes(path, {reinterpret_cast<const uint8*>(text.data()), text.size()}, mode);
}

auto write_bytes(
    const std::filesystem::path& path, std::span<const uint8> bytes, write_mode mode
) -> std::expected<void, file_error> {
    if (!valid_path(path)) {
        return std::unexpected{file_error{
            path, file_operation::open, std::make_error_code(std::errc::invalid_argument)
        }};
    }
    if (mode == write_mode::overwrite) {
        const auto handle = open_native(path, true, false);
        if (!handle) {
            return std::unexpected{file_error{path, file_operation::open, handle.error()}};
        }
        return write_all(path, *handle, bytes);
    }
    for (uint32 attempt = 0; attempt < 64; ++attempt) {
        const auto pending = temporary_path(path);
        const auto handle  = open_native(pending, true, true);
        if (!handle) {
            if (handle.error() == std::errc::file_exists) {
                continue;
            }
            return std::unexpected{file_error{path, file_operation::open, handle.error()}};
        }
        temporary_file cleanup{pending};
        const auto written = write_all(path, *handle, bytes);
        if (!written) {
            return written;
        }
        if (const auto error = replace_native(pending, path)) {
            return std::unexpected{file_error{path, file_operation::replace, error}};
        }
        cleanup.released();
        return {};
    }
    return std::unexpected{
        file_error{path, file_operation::open, std::make_error_code(std::errc::file_exists)}
    };
}

}  // namespace vw::fs
