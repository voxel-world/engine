module;

#ifdef _WIN32
#define NOMINMAX
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#else
#include <fcntl.h>
#include <stdio.h>
#include <sys/stat.h>
#include <unistd.h>

#include <cerrno>
#if defined(__linux__)
#include <linux/fs.h>
#endif
#endif

module vw.core;

import std;

namespace vw::fs {
namespace {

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

auto invalid_path(
    const std::filesystem::path& path, file_operation operation
) -> file_error {
    return {path, operation, std::make_error_code(std::errc::invalid_argument)};
}

auto closed_error(
    const std::filesystem::path& path, file_operation operation
) -> file_error {
    return {path, operation, std::make_error_code(std::errc::bad_file_descriptor)};
}

#ifdef _WIN32
auto native(
    int64 handle
) -> HANDLE {
    return reinterpret_cast<HANDLE>(static_cast<std::intptr_t>(handle));
}
#else
auto native(
    int64 handle
) -> int32 {
    return static_cast<int32>(handle);
}
#endif

auto open_native(
    const std::filesystem::path& path, bool writing, write_mode mode
) -> std::expected<int64, std::error_code> {
#ifdef _WIN32
    const DWORD access   = writing ? GENERIC_WRITE : GENERIC_READ;
    const DWORD creation = !writing ?
        OPEN_EXISTING :
        (mode == write_mode::append ?
             OPEN_ALWAYS :
             (mode == write_mode::create_new ? CREATE_NEW : CREATE_ALWAYS));
    const auto handle    = CreateFileW(
        path.c_str(),
        access,
        FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
        nullptr,
        creation,
        FILE_ATTRIBUTE_NORMAL |
            (writing && mode == write_mode::create_new ? FILE_FLAG_OPEN_REPARSE_POINT : 0),
        nullptr
    );
    if (handle == INVALID_HANDLE_VALUE) {
        return std::unexpected{last_error()};
    }
    return static_cast<int64>(reinterpret_cast<std::intptr_t>(handle));
#else
    const int32 flags = !writing ?
        O_RDONLY :
        (O_WRONLY | O_CREAT |
         (mode == write_mode::append ?
              O_APPEND :
              (mode == write_mode::create_new ? O_EXCL : O_TRUNC)));
    int32 handle;
    do {
        handle = ::open(path.c_str(), flags | O_CLOEXEC, 0666);
    } while (handle < 0 && errno == EINTR);
    if (handle < 0) {
        return std::unexpected{last_error()};
    }
    struct stat info{};
    if (::fstat(handle, &info) != 0) {
        const auto error = last_error();
        ::close(handle);
        return std::unexpected{error};
    }
    if (S_ISDIR(info.st_mode)) {
        ::close(handle);
        return std::unexpected{std::make_error_code(std::errc::is_a_directory)};
    }
    return handle;
#endif
}

auto open_random_native(
    const std::filesystem::path& path
) -> std::expected<int64, std::error_code> {
#ifdef _WIN32
    const auto handle = CreateFileW(
        path.c_str(),
        GENERIC_READ | GENERIC_WRITE,
        FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
        nullptr,
        OPEN_ALWAYS,
        FILE_ATTRIBUTE_NORMAL,
        nullptr
    );
    if (handle == INVALID_HANDLE_VALUE) {
        return std::unexpected{last_error()};
    }
    return static_cast<int64>(reinterpret_cast<std::intptr_t>(handle));
#else
    int32 handle;
    do {
        handle = ::open(path.c_str(), O_RDWR | O_CREAT | O_CLOEXEC, 0666);
    } while (handle < 0 && errno == EINTR);
    if (handle < 0) {
        return std::unexpected{last_error()};
    }
    return handle;
#endif
}

auto close_native(
    int64 handle
) noexcept -> std::error_code {
#ifdef _WIN32
    if (!CloseHandle(native(handle))) {
#else
    if (::close(native(handle)) != 0) {
#endif
        return last_error();
    }
    return {};
}

auto flush_native(
    int64 handle
) -> std::error_code {
#ifdef _WIN32
    if (!FlushFileBuffers(native(handle))) {
#else
    int32 result;
    do {
        result = ::fsync(native(handle));
    } while (result < 0 && errno == EINTR);
    if (result < 0) {
#endif
        return last_error();
    }
    return {};
}

auto transfer_read(
    int64 handle, std::span<uint8> bytes
) -> std::expected<uint64, std::error_code> {
    bytes = bytes.first(std::min(bytes.size(), transfer_size));
#ifdef _WIN32
    DWORD count{};
    if (!ReadFile(
            native(handle), bytes.data(), static_cast<DWORD>(bytes.size()), &count, nullptr
        )) {
        return std::unexpected{last_error()};
    }
#else
    ssize_t count;
    do {
        count = ::read(native(handle), bytes.data(), bytes.size());
    } while (count < 0 && errno == EINTR);
    if (count < 0) {
        return std::unexpected{last_error()};
    }
#endif
    return static_cast<uint64>(count);
}

auto transfer_write(
    int64 handle, std::span<const uint8> bytes, [[maybe_unused]] bool append
) -> std::expected<uint64, std::error_code> {
    bytes = bytes.first(std::min(bytes.size(), transfer_size));
#ifdef _WIN32
    DWORD count{};
    OVERLAPPED offset{};
    offset.Offset     = std::numeric_limits<DWORD>::max();
    offset.OffsetHigh = std::numeric_limits<DWORD>::max();
    if (!WriteFile(
            native(handle),
            bytes.data(),
            static_cast<DWORD>(bytes.size()),
            &count,
            append ? &offset : nullptr
        )) {
        return std::unexpected{last_error()};
    }
#else
    ssize_t count;
    do {
        count = ::write(native(handle), bytes.data(), bytes.size());
    } while (count < 0 && errno == EINTR);
    if (count < 0) {
        return std::unexpected{last_error()};
    }
#endif
    return static_cast<uint64>(count);
}

auto read_native_at(
    int64 handle, uint64 offset, std::span<uint8> bytes
) -> std::expected<uint64, std::error_code> {
    bytes = bytes.first(std::min(bytes.size(), transfer_size));
#ifdef _WIN32
    DWORD count{};
    OVERLAPPED at{};
    at.Offset     = static_cast<DWORD>(offset);
    at.OffsetHigh = static_cast<DWORD>(offset >> 32U);
    if (!ReadFile(native(handle), bytes.data(), static_cast<DWORD>(bytes.size()), &count, &at)) {
        if (GetLastError() == ERROR_HANDLE_EOF) {
            return 0;
        }
        return std::unexpected{last_error()};
    }
#else
    ssize_t count;
    do {
        count = ::pread(native(handle), bytes.data(), bytes.size(), static_cast<off_t>(offset));
    } while (count < 0 && errno == EINTR);
    if (count < 0) {
        return std::unexpected{last_error()};
    }
#endif
    return static_cast<uint64>(count);
}

auto write_native_at(
    int64 handle, uint64 offset, std::span<const uint8> bytes
) -> std::expected<uint64, std::error_code> {
    bytes = bytes.first(std::min(bytes.size(), transfer_size));
#ifdef _WIN32
    DWORD count{};
    OVERLAPPED at{};
    at.Offset     = static_cast<DWORD>(offset);
    at.OffsetHigh = static_cast<DWORD>(offset >> 32U);
    if (!WriteFile(native(handle), bytes.data(), static_cast<DWORD>(bytes.size()), &count, &at)) {
        return std::unexpected{last_error()};
    }
#else
    ssize_t count;
    do {
        count = ::pwrite(native(handle), bytes.data(), bytes.size(), static_cast<off_t>(offset));
    } while (count < 0 && errno == EINTR);
    if (count < 0) {
        return std::unexpected{last_error()};
    }
#endif
    return static_cast<uint64>(count);
}

auto resize_native(
    int64 handle, uint64 size
) -> std::error_code {
#ifdef _WIN32
    FILE_END_OF_FILE_INFO end{};
    end.EndOfFile.QuadPart = static_cast<LONGLONG>(size);
    if (!SetFileInformationByHandle(native(handle), FileEndOfFileInfo, &end, sizeof(end))) {
#else
    int32 result;
    do {
        result = ::ftruncate(native(handle), static_cast<off_t>(size));
    } while (result < 0 && errno == EINTR);
    if (result < 0) {
#endif
        return last_error();
    }
    return {};
}

auto seek_native(
    int64 handle, int64 offset, bool current
) -> std::expected<uint64, std::error_code> {
#ifdef _WIN32
    LARGE_INTEGER distance{};
    distance.QuadPart = offset;
    LARGE_INTEGER position{};
    if (!SetFilePointerEx(
            native(handle), distance, &position, current ? FILE_CURRENT : FILE_BEGIN
        )) {
        return std::unexpected{last_error()};
    }
    return static_cast<uint64>(position.QuadPart);
#else
    const auto position =
        ::lseek(native(handle), static_cast<off_t>(offset), current ? SEEK_CUR : SEEK_SET);
    if (position < 0) {
        return std::unexpected{last_error()};
    }
    return static_cast<uint64>(position);
#endif
}

auto size_native(
    int64 handle
) -> std::expected<uint64, std::error_code> {
#ifdef _WIN32
    LARGE_INTEGER size{};
    if (!GetFileSizeEx(native(handle), &size)) {
        return std::unexpected{last_error()};
    }
    return static_cast<uint64>(size.QuadPart);
#else
    struct stat info{};
    if (::fstat(native(handle), &info) != 0) {
        return std::unexpected{last_error()};
    }
    return static_cast<uint64>(info.st_size);
#endif
}

auto replace_native(
    const std::filesystem::path& from, const std::filesystem::path& to
) noexcept -> std::error_code {
#ifdef _WIN32
    if (!MoveFileExW(from.c_str(), to.c_str(), MOVEFILE_REPLACE_EXISTING)) {
#else
    if (::rename(from.c_str(), to.c_str()) != 0) {
#endif
        return last_error();
    }
    return {};
}

auto remove_temporary(
    const std::filesystem::path& path
) noexcept -> void {
#ifdef _WIN32
    static_cast<void>(DeleteFileW(path.c_str()));
#else
    static_cast<void>(::unlink(path.c_str()));
#endif
}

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

auto operation_name(
    file_operation operation
) -> std::string_view {
    switch (operation) {
        case file_operation::open:
            return "open";
        case file_operation::read:
            return "read";
        case file_operation::write:
            return "write";
        case file_operation::seek:
            return "seek";
        case file_operation::flush:
            return "flush";
        case file_operation::close:
            return "close";
        case file_operation::status:
            return "inspect";
        case file_operation::read_directory:
            return "read directory";
        case file_operation::create_directory:
            return "create directory";
        case file_operation::copy:
            return "copy";
        case file_operation::rename:
            return "rename";
        case file_operation::remove:
            return "remove";
        case file_operation::replace:
            return "replace";
        case file_operation::resize:
            return "resize";
    }
    std::unreachable();
}

auto path_text(
    const std::filesystem::path& path
) -> std::string {
    const auto text = path.generic_u8string();
    return {reinterpret_cast<const char*>(text.data()), text.size()};
}

template <typename Buffer>
auto read_all(
    const std::filesystem::path& path, std::optional<uint64> max_bytes
) -> std::expected<Buffer, file_error> {
    auto opened = file_reader::open(path);
    if (!opened) {
        return std::unexpected{opened.error()};
    }
    auto reader = std::move(*opened);
    Buffer result;
    const uint64 limit = std::min(max_bytes.value_or(result.max_size()), uint64{result.max_size()});
    const auto size    = reader.size();
    if (!size) {
        return std::unexpected{size.error()};
    }
    const auto too_large = [&] {
        return std::unexpected{
            file_error{path, file_operation::read, std::make_error_code(std::errc::file_too_large)}
        };
    };
    if (*size > limit) {
        return too_large();
    }
    result.reserve(static_cast<std::size_t>(*size));
    for (;;) {
        const auto used = result.size();
        if (used == limit) {
            std::array<uint8, 1> probe;
            const auto count = reader.read(probe);
            if (!count) {
                return std::unexpected{count.error()};
            }
            if (*count != 0) {
                return too_large();
            }
            break;
        }
        const auto available =
            static_cast<std::size_t>(std::min<uint64>(transfer_size, limit - used));
        result.resize(used + available);
        const auto count = reader.read(std::span{result}.subspan(used));
        if (!count) {
            return std::unexpected{count.error()};
        }
        result.resize(used + static_cast<std::size_t>(*count));
        if (*count == 0) {
            break;
        }
    }
    if (auto closed = reader.close(); !closed) {
        return std::unexpected{closed.error()};
    }
    return result;
}

}  // namespace

auto file_error::describe() const -> std::string {
    if (destination) {
        return std::format(
            "{} -> {}: cannot {}: {}",
            path_text(path),
            path_text(*destination),
            operation_name(operation),
            code.message()
        );
    }
    return std::format(
        "{}: cannot {}: {}", path_text(path), operation_name(operation), code.message()
    );
}

file_reader::file_reader(
    std::filesystem::path path, int64 handle
)
    : path_(std::move(path)), handle_(handle) {}

file_reader::~file_reader() {
    close_();
}

file_reader::file_reader(
    file_reader&& other
) noexcept
    : path_(std::move(other.path_))
    , handle_(std::exchange(other.handle_, -1))
    , close_error_(std::exchange(other.close_error_, {})) {}

auto file_reader::operator=(
    file_reader&& other
) noexcept -> file_reader& {
    if (this != &other) {
        close_();
        path_        = std::move(other.path_);
        handle_      = std::exchange(other.handle_, -1);
        close_error_ = std::exchange(other.close_error_, {});
    }
    return *this;
}

auto file_reader::open(
    const std::filesystem::path& path
) -> std::expected<file_reader, file_error> {
    if (!valid_path(path)) {
        return std::unexpected{invalid_path(path, file_operation::open)};
    }
    auto stored_path  = path;
    const auto handle = open_native(path, false, write_mode::overwrite);
    if (!handle) {
        return std::unexpected{file_error{path, file_operation::open, handle.error()}};
    }
    return file_reader{std::move(stored_path), *handle};
}

auto file_reader::read(
    std::span<uint8> destination
) -> std::expected<uint64, file_error> {
    if (handle_ == -1) {
        return std::unexpected{closed_error(path_, file_operation::read)};
    }
    if (destination.empty()) {
        return 0;
    }
    const auto count = transfer_read(handle_, destination);
    if (!count) {
        return std::unexpected{file_error{path_, file_operation::read, count.error()}};
    }
    return *count;
}

auto file_reader::read(
    std::span<char> destination
) -> std::expected<uint64, file_error> {
    return read(std::span{reinterpret_cast<uint8*>(destination.data()), destination.size()});
}

auto file_reader::seek(
    uint64 offset
) -> std::expected<void, file_error> {
    if (handle_ == -1) {
        return std::unexpected{closed_error(path_, file_operation::seek)};
    }
    if (offset > static_cast<uint64>(std::numeric_limits<int64>::max())) {
        return std::unexpected{file_error{
            path_, file_operation::seek, std::make_error_code(std::errc::invalid_argument)
        }};
    }
    const auto position = seek_native(handle_, static_cast<int64>(offset), false);
    if (!position) {
        return std::unexpected{file_error{path_, file_operation::seek, position.error()}};
    }
    return {};
}

auto file_reader::position() const -> std::expected<uint64, file_error> {
    if (handle_ == -1) {
        return std::unexpected{closed_error(path_, file_operation::seek)};
    }
    const auto position = seek_native(handle_, 0, true);
    if (!position) {
        return std::unexpected{file_error{path_, file_operation::seek, position.error()}};
    }
    return *position;
}

auto file_reader::size() const -> std::expected<uint64, file_error> {
    if (handle_ == -1) {
        return std::unexpected{closed_error(path_, file_operation::status)};
    }
    const auto size = size_native(handle_);
    if (!size) {
        return std::unexpected{file_error{path_, file_operation::status, size.error()}};
    }
    return *size;
}

auto file_reader::close_() noexcept -> void {
    if (handle_ != -1) {
        close_error_ = close_native(std::exchange(handle_, -1));
    }
}

auto file_reader::close() -> std::expected<void, file_error> {
    close_();
    if (close_error_) {
        return std::unexpected{file_error{path_, file_operation::close, close_error_}};
    }
    return {};
}

file_writer::file_writer(
    std::filesystem::path path, int64 handle, std::filesystem::path pending, bool append
)
    : path_(std::move(path)), pending_(std::move(pending)), handle_(handle), append_(append) {}

file_writer::~file_writer() {
    close_();
}

file_writer::file_writer(
    file_writer&& other
) noexcept
    : path_(std::move(other.path_))
    , pending_(std::move(other.pending_))
    , handle_(std::exchange(other.handle_, -1))
    , error_(std::exchange(other.error_, {}))
    , error_operation_(other.error_operation_)
    , append_(other.append_) {}

auto file_writer::operator=(
    file_writer&& other
) noexcept -> file_writer& {
    if (this != &other) {
        close_();
        path_            = std::move(other.path_);
        pending_         = std::move(other.pending_);
        handle_          = std::exchange(other.handle_, -1);
        error_           = std::exchange(other.error_, {});
        error_operation_ = other.error_operation_;
        append_          = other.append_;
    }
    return *this;
}

auto file_writer::open(
    const std::filesystem::path& path, write_mode mode
) -> std::expected<file_writer, file_error> {
    if (!valid_path(path)) {
        return std::unexpected{invalid_path(path, file_operation::open)};
    }
    if (mode != write_mode::overwrite && mode != write_mode::append &&
        mode != write_mode::create_new && mode != write_mode::replace) {
        return std::unexpected{invalid_path(path, file_operation::open)};
    }
    auto stored_path = path;
    if (mode != write_mode::replace) {
        const auto handle = open_native(path, true, mode);
        if (!handle) {
            return std::unexpected{file_error{path, file_operation::open, handle.error()}};
        }
        return file_writer{std::move(stored_path), *handle, {}, mode == write_mode::append};
    }
    for (uint32 attempt = 0; attempt < 64; ++attempt) {
        auto pending      = temporary_path(path);
        const auto handle = open_native(pending, true, write_mode::create_new);
        if (!handle) {
            if (handle.error() == std::errc::file_exists) {
                continue;
            }
            return std::unexpected{file_error{path, file_operation::open, handle.error()}};
        }
        return file_writer{std::move(stored_path), *handle, std::move(pending)};
    }
    return std::unexpected{
        file_error{path, file_operation::open, std::make_error_code(std::errc::file_exists)}
    };
}

auto file_writer::result_() const -> std::expected<void, file_error> {
    if (error_) {
        return std::unexpected{file_error{path_, error_operation_, error_}};
    }
    return {};
}

auto file_writer::write(
    std::span<const uint8> bytes
) -> std::expected<void, file_error> {
    if (error_) {
        return result_();
    }
    if (handle_ == -1) {
        return std::unexpected{closed_error(path_, file_operation::write)};
    }
    while (!bytes.empty()) {
        const auto count = transfer_write(handle_, bytes, append_);
        if (!count || *count == 0) {
            error_           = count ? std::make_error_code(std::errc::io_error) : count.error();
            error_operation_ = file_operation::write;
            return result_();
        }
        bytes = bytes.subspan(static_cast<std::size_t>(*count));
    }
    return {};
}

auto file_writer::write_text(
    std::string_view text
) -> std::expected<void, file_error> {
    return write({reinterpret_cast<const uint8*>(text.data()), text.size()});
}

auto file_writer::flush() -> std::expected<void, file_error> {
    if (error_) {
        return result_();
    }
    if (handle_ == -1) {
        return std::unexpected{closed_error(path_, file_operation::flush)};
    }
    if (const auto error = flush_native(handle_)) {
        error_           = error;
        error_operation_ = file_operation::flush;
    }
    return result_();
}

auto file_writer::close_() noexcept -> void {
    if (handle_ == -1) {
        return;
    }
    if (const auto error = close_native(std::exchange(handle_, -1)); error && !error_) {
        error_           = error;
        error_operation_ = file_operation::close;
    }
    if (!pending_.empty()) {
        if (!error_) {
            error_           = replace_native(pending_, path_);
            error_operation_ = file_operation::replace;
        }
        if (error_) {
            remove_temporary(pending_);
        }
        pending_.clear();
    }
}

auto file_writer::close() -> std::expected<void, file_error> {
    close_();
    return result_();
}

random_file::random_file(
    std::filesystem::path path, int64 handle
)
    : path_(std::move(path)), handle_(handle) {}

random_file::~random_file() {
    if (handle_ != -1) {
        static_cast<void>(close_native(handle_));
    }
}

random_file::random_file(
    random_file&& other
) noexcept
    : path_(std::move(other.path_)), handle_(std::exchange(other.handle_, -1)) {}

auto random_file::operator=(
    random_file&& other
) noexcept -> random_file& {
    if (this != &other) {
        if (handle_ != -1) {
            static_cast<void>(close_native(handle_));
        }
        path_   = std::move(other.path_);
        handle_ = std::exchange(other.handle_, -1);
    }
    return *this;
}

auto random_file::open(
    const std::filesystem::path& path
) -> std::expected<random_file, file_error> {
    if (!valid_path(path)) {
        return std::unexpected{invalid_path(path, file_operation::open)};
    }
    auto stored_path  = path;
    const auto handle = open_random_native(path);
    if (!handle) {
        return std::unexpected{file_error{path, file_operation::open, handle.error()}};
    }
    return random_file{std::move(stored_path), *handle};
}

auto random_file::read_at(
    uint64 offset, std::span<uint8> destination
) const -> std::expected<uint64, file_error> {
    if (handle_ == -1) {
        return std::unexpected{closed_error(path_, file_operation::read)};
    }
    uint64 total = 0;
    while (!destination.empty()) {
        const auto count = read_native_at(handle_, offset + total, destination);
        if (!count) {
            return std::unexpected{file_error{path_, file_operation::read, count.error()}};
        }
        if (*count == 0) {
            break;
        }
        total += *count;
        destination = destination.subspan(static_cast<std::size_t>(*count));
    }
    return total;
}

auto random_file::write_at(
    uint64 offset, std::span<const uint8> bytes
) -> std::expected<void, file_error> {
    if (handle_ == -1) {
        return std::unexpected{closed_error(path_, file_operation::write)};
    }
    while (!bytes.empty()) {
        const auto count = write_native_at(handle_, offset, bytes);
        if (!count || *count == 0) {
            return std::unexpected{file_error{
                path_,
                file_operation::write,
                count ? std::make_error_code(std::errc::io_error) : count.error()
            }};
        }
        offset += *count;
        bytes = bytes.subspan(static_cast<std::size_t>(*count));
    }
    return {};
}

auto random_file::flush() -> std::expected<void, file_error> {
    if (handle_ == -1) {
        return std::unexpected{closed_error(path_, file_operation::flush)};
    }
    if (const auto error = flush_native(handle_)) {
        return std::unexpected{file_error{path_, file_operation::flush, error}};
    }
    return {};
}

auto random_file::size() const -> std::expected<uint64, file_error> {
    if (handle_ == -1) {
        return std::unexpected{closed_error(path_, file_operation::status)};
    }
    const auto size = size_native(handle_);
    if (!size) {
        return std::unexpected{file_error{path_, file_operation::status, size.error()}};
    }
    return *size;
}

auto random_file::resize(
    uint64 size
) -> std::expected<void, file_error> {
    if (handle_ == -1) {
        return std::unexpected{closed_error(path_, file_operation::resize)};
    }
    if (const auto error = resize_native(handle_, size)) {
        return std::unexpected{file_error{path_, file_operation::resize, error}};
    }
    return {};
}

auto read_text(
    const std::filesystem::path& path, std::optional<uint64> max_bytes
) -> std::expected<std::string, file_error> {
    return read_all<std::string>(path, max_bytes);
}

auto read_bytes(
    const std::filesystem::path& path, std::optional<uint64> max_bytes
) -> std::expected<std::vector<uint8>, file_error> {
    return read_all<std::vector<uint8>>(path, max_bytes);
}

auto write_text(
    const std::filesystem::path& path, std::string_view text, write_mode mode
) -> std::expected<void, file_error> {
    return write_bytes(path, {reinterpret_cast<const uint8*>(text.data()), text.size()}, mode);
}

auto write_bytes(
    const std::filesystem::path& path, std::span<const uint8> bytes, write_mode mode
) -> std::expected<void, file_error> {
    auto opened = file_writer::open(path, mode);
    if (!opened) {
        return std::unexpected{opened.error()};
    }
    auto writer = std::move(*opened);
    if (const auto written = writer.write(bytes); !written) {
        return written;
    }
    return writer.close();
}

auto status(
    const std::filesystem::path& path
) -> std::expected<std::filesystem::file_status, file_error> {
    if (!valid_path(path)) {
        return std::unexpected{invalid_path(path, file_operation::status)};
    }
    std::error_code error;
    const auto result = std::filesystem::symlink_status(path, error);
    if (error && error != std::errc::no_such_file_or_directory) {
        return std::unexpected{file_error{path, file_operation::status, error}};
    }
    return result;
}

auto exists(
    const std::filesystem::path& path
) -> std::expected<bool, file_error> {
    const auto info = vw::fs::status(path);
    if (!info) {
        return std::unexpected{info.error()};
    }
    return std::filesystem::exists(*info);
}

auto file_size(
    const std::filesystem::path& path
) -> std::expected<uint64, file_error> {
    if (!valid_path(path)) {
        return std::unexpected{invalid_path(path, file_operation::status)};
    }
    std::error_code error;
    const auto info = std::filesystem::status(path, error);
    if (error) {
        return std::unexpected{file_error{path, file_operation::status, error}};
    }
    if (!std::filesystem::is_regular_file(info)) {
        return std::unexpected{file_error{
            path,
            file_operation::status,
            std::make_error_code(
                std::filesystem::is_directory(info) ?
                    std::errc::is_a_directory :
                    std::errc::invalid_argument
            )
        }};
    }
    const auto size = std::filesystem::file_size(path, error);
    if (error) {
        return std::unexpected{file_error{path, file_operation::status, error}};
    }
    return static_cast<uint64>(size);
}

auto read_directory(
    const std::filesystem::path& path
) -> std::expected<std::vector<directory_entry>, file_error> {
    if (!valid_path(path)) {
        return std::unexpected{invalid_path(path, file_operation::read_directory)};
    }
    std::error_code error;
    std::filesystem::directory_iterator current{path, error};
    const std::filesystem::directory_iterator end;
    std::vector<directory_entry> entries;
    while (!error && current != end) {
        const auto info = current->symlink_status(error);
        if (error) {
            return std::unexpected{file_error{current->path(), file_operation::status, error}};
        }
        entries.push_back({current->path(), info.type()});
        current.increment(error);
    }
    if (error) {
        return std::unexpected{file_error{path, file_operation::read_directory, error}};
    }
    return entries;
}

auto create_directory(
    const std::filesystem::path& path
) -> std::expected<bool, file_error> {
    if (!valid_path(path)) {
        return std::unexpected{invalid_path(path, file_operation::create_directory)};
    }
    std::error_code error;
    const bool created = std::filesystem::create_directory(path, error);
    if (error) {
        std::error_code inspection_error;
        if (std::filesystem::is_directory(path, inspection_error) && !inspection_error) {
            return false;
        }
        return std::unexpected{file_error{path, file_operation::create_directory, error}};
    }
    return created;
}

auto copy_file(
    const std::filesystem::path& source, const std::filesystem::path& destination
) -> std::expected<void, file_error> {
    if (!valid_path(source) || !valid_path(destination)) {
        return std::unexpected{file_error{
            source,
            file_operation::copy,
            std::make_error_code(std::errc::invalid_argument),
            destination
        }};
    }
    const auto failed = [&](const file_error& error) {
        return std::unexpected{file_error{source, file_operation::copy, error.code, destination}};
    };
    auto reader = file_reader::open(source);
    if (!reader) {
        return failed(reader.error());
    }
    auto writer = file_writer::open(destination, write_mode::create_new);
    if (!writer) {
        return failed(writer.error());
    }
    std::array<uint8, transfer_size> buffer;
    for (;;) {
        const auto count = reader->read(buffer);
        if (!count) {
            return failed(count.error());
        }
        if (*count == 0) {
            break;
        }
        const auto written =
            writer->write(std::span{buffer}.first(static_cast<std::size_t>(*count)));
        if (!written) {
            return failed(written.error());
        }
    }
    if (const auto closed = writer->close(); !closed) {
        return failed(closed.error());
    }
    if (const auto closed = reader->close(); !closed) {
        return failed(closed.error());
    }
    return {};
}

auto rename(
    const std::filesystem::path& source, const std::filesystem::path& destination
) -> std::expected<void, file_error> {
    if (!valid_path(source) || !valid_path(destination)) {
        return std::unexpected{file_error{
            source,
            file_operation::rename,
            std::make_error_code(std::errc::invalid_argument),
            destination
        }};
    }
    std::error_code error;
#ifdef _WIN32
    if (!MoveFileExW(source.c_str(), destination.c_str(), 0)) {
        error = last_error();
    }
#elif defined(__linux__)
    if (::renameat2(AT_FDCWD, source.c_str(), AT_FDCWD, destination.c_str(), RENAME_NOREPLACE) !=
        0) {
        error = last_error();
    }
#elif defined(__APPLE__)
    if (::renamex_np(source.c_str(), destination.c_str(), RENAME_EXCL) != 0) {
        error = last_error();
    }
#else
    error = std::make_error_code(std::errc::operation_not_supported);
#endif
    if (error) {
        return std::unexpected{file_error{source, file_operation::rename, error, destination}};
    }
    return {};
}

auto remove(
    const std::filesystem::path& path
) -> std::expected<bool, file_error> {
    if (!valid_path(path)) {
        return std::unexpected{invalid_path(path, file_operation::remove)};
    }
    std::error_code error;
    const bool removed = std::filesystem::remove(path, error);
    if (error) {
        return std::unexpected{file_error{path, file_operation::remove, error}};
    }
    return removed;
}

}  // namespace vw::fs
