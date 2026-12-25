#ifdef _WIN32
#define NOMINMAX
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#endif

#include <catch2/catch_test_macros.hpp>

import std;
import vw.core;
import vw.testing.scratch;

namespace {

#ifdef _WIN32
class native_file_lock final {
public:
    explicit native_file_lock(
        const std::filesystem::path& path
    )
        : handle_(CreateFileW(
              path.c_str(),
              GENERIC_READ | GENERIC_WRITE,
              FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
              nullptr,
              OPEN_EXISTING,
              FILE_ATTRIBUTE_NORMAL,
              nullptr
          )) {}

    ~native_file_lock() {
        if (locked_) {
            static_cast<void>(UnlockFileEx(handle_, 0, 1, 0, &overlapped_));
        }
        if (handle_ != INVALID_HANDLE_VALUE) {
            static_cast<void>(CloseHandle(handle_));
        }
    }

    native_file_lock(const native_file_lock&)                    = delete;
    auto operator=(const native_file_lock&) -> native_file_lock& = delete;

    [[nodiscard]] auto lock() -> bool {
        if (handle_ == INVALID_HANDLE_VALUE) {
            return false;
        }
        locked_ =
            LockFileEx(
                handle_, LOCKFILE_EXCLUSIVE_LOCK | LOCKFILE_FAIL_IMMEDIATELY, 0, 1, 0, &overlapped_
            ) != 0;
        return locked_;
    }

    [[nodiscard]] auto unlock() -> bool {
        if (!locked_ || !UnlockFileEx(handle_, 0, 1, 0, &overlapped_)) {
            return false;
        }
        locked_ = false;
        return true;
    }

private:
    HANDLE handle_ = INVALID_HANDLE_VALUE;
    OVERLAPPED overlapped_{};
    bool locked_ = false;
};
#endif

class file_workspace final {
public:
    [[nodiscard]] auto path() const -> const std::filesystem::path& {
        return scratch_.path();
    }

private:
    vw::testing::scratch_directory scratch_{"files"};
};

auto entries_in(
    const std::filesystem::path& path
) -> vw::uint32 {
    vw::uint32 count = 0;
    for (const auto& entry : std::filesystem::directory_iterator{path}) {
        static_cast<void>(entry);
        ++count;
    }
    return count;
}

}  // namespace

TEST_CASE(
    "files preserve text bytes and unicode paths", "[files]"
) {
    const file_workspace workspace;
    const auto path = workspace.path() / std::filesystem::path{u8"палитра-日本語.txt"};
    const std::string text{"\xef\xbb\xbfhello\r\nworld\n\0tail", 21};

    REQUIRE(vw::fs::write_text(path, text));
    const auto read = vw::fs::read_text(path);
    REQUIRE(read);
    CHECK(*read == text);

    REQUIRE(vw::fs::write_text(path, "short"));
    REQUIRE(vw::fs::read_text(path));
    CHECK(*vw::fs::read_text(path) == "short");
}

TEST_CASE(
    "files round trip binary across transfer boundaries", "[files]"
) {
    const file_workspace workspace;
    const auto path = workspace.path() / "bytes.bin";
    std::vector<vw::uint8> bytes(200003);
    for (std::size_t index = 0; index < bytes.size(); ++index) {
        bytes[index] = static_cast<vw::uint8>(index % 256);
    }

    REQUIRE(vw::fs::write_bytes(path, bytes));
    const auto read = vw::fs::read_bytes(path);
    REQUIRE(read);
    CHECK(*read == bytes);
}

TEST_CASE(
    "empty files are successful values", "[files]"
) {
    const file_workspace workspace;
    const auto path = workspace.path() / "empty";
    REQUIRE(vw::fs::write_text(path, {}));
    const auto text = vw::fs::read_text(path);
    REQUIRE(text);
    CHECK(text->empty());
    REQUIRE(vw::fs::write_bytes(path, {}, vw::fs::write_mode::replace));
    const auto bytes = vw::fs::read_bytes(path);
    REQUIRE(bytes);
    CHECK(bytes->empty());
}

TEST_CASE(
    "file errors retain their path operation and system cause", "[files]"
) {
    const file_workspace workspace;
    const auto path = workspace.path() / std::filesystem::path{u8"отсутствует-日本語"} / "file.txt";
    const auto read = vw::fs::read_text(path);
    REQUIRE_FALSE(read);
    CHECK(read.error().path == path);
    CHECK(read.error().operation == vw::fs::file_operation::open);
    CHECK(read.error().code == std::errc::no_such_file_or_directory);
    CHECK_FALSE(read.error().describe().empty());

    for (const auto mode : {vw::fs::write_mode::overwrite, vw::fs::write_mode::replace}) {
        const auto written = vw::fs::write_text(path, "text", mode);
        REQUIRE_FALSE(written);
        CHECK(written.error().path == path);
        CHECK(written.error().operation == vw::fs::file_operation::open);
        CHECK(written.error().code == std::errc::no_such_file_or_directory);
    }
    CHECK_FALSE(std::filesystem::exists(path.parent_path()));
}

TEST_CASE(
    "file replacement creates and replaces a complete document", "[files]"
) {
    const file_workspace workspace;
    const auto path = workspace.path() / "document.txt";
    REQUIRE(vw::fs::write_text(path, "original", vw::fs::write_mode::replace));
    REQUIRE(vw::fs::write_text(path, "replacement", vw::fs::write_mode::replace));
    const auto read = vw::fs::read_text(path);
    REQUIRE(read);
    CHECK(*read == "replacement");
    CHECK(entries_in(workspace.path()) == 1);
}

TEST_CASE(
    "failed replacement preserves its destination and removes temporary files", "[files]"
) {
    const file_workspace workspace;
    const auto destination = workspace.path() / "document";
    REQUIRE(std::filesystem::create_directory(destination));
    const auto original = destination / "original.txt";
    REQUIRE(vw::fs::write_text(original, "keep this document"));

    const auto written =
        vw::fs::write_text(destination, "replacement", vw::fs::write_mode::replace);
    REQUIRE_FALSE(written);
    CHECK(written.error().path == destination);
    CHECK(written.error().operation == vw::fs::file_operation::replace);
    CHECK(written.error().code);
    const auto read = vw::fs::read_text(original);
    REQUIRE(read);
    CHECK(*read == "keep this document");
    CHECK(entries_in(workspace.path()) == 1);
    CHECK(entries_in(destination) == 1);
}

TEST_CASE(
    "invalid paths cannot truncate their valid prefix", "[files]"
) {
    const file_workspace workspace;
    const auto original = workspace.path() / "original.txt";
    REQUIRE(vw::fs::write_text(original, "preserve"));
    auto invalid = original.native();
    invalid.push_back(std::filesystem::path::value_type{});
    invalid += std::filesystem::path{"suffix"}.native();
    const std::filesystem::path path{invalid};

    CHECK_FALSE(vw::fs::read_text(path));
    CHECK_FALSE(vw::fs::read_bytes({}));
    for (const auto mode : {vw::fs::write_mode::overwrite, vw::fs::write_mode::replace}) {
        const auto written = vw::fs::write_text(path, "discard", mode);
        REQUIRE_FALSE(written);
        CHECK(written.error().code == std::errc::invalid_argument);
    }
    const auto read = vw::fs::read_text(original);
    REQUIRE(read);
    CHECK(*read == "preserve");
    CHECK(entries_in(workspace.path()) == 1);
}

TEST_CASE(
    "directories are not readable file contents", "[files]"
) {
    const file_workspace workspace;
    CHECK_FALSE(vw::fs::read_bytes(workspace.path()));
    CHECK_FALSE(vw::fs::write_text(workspace.path(), "text"));
}

TEST_CASE(
    "concurrent file replacement keeps complete independent writes", "[files]"
) {
    const file_workspace workspace;
    const auto path = workspace.path() / "document";
    const std::string first(150001, 'a');
    const std::string second(160003, 'b');
    struct writer_result {
        vw::uint32 completed = 0;
        std::optional<vw::fs::file_error> error;
    };
    const auto write = [&path](const std::string& text) -> writer_result {
        writer_result result;
        for (vw::uint32 index = 0; index < 12; ++index) {
            const auto written = vw::fs::write_text(path, text, vw::fs::write_mode::replace);
            if (!written) {
                result.error = written.error();
                break;
            }
            ++result.completed;
        }
        return result;
    };
    auto one                 = std::async(std::launch::async, [&] { return write(first); });
    auto two                 = std::async(std::launch::async, [&] { return write(second); });
    const auto first_result  = one.get();
    const auto second_result = two.get();
    REQUIRE(first_result.completed + second_result.completed > 0);
    for (const auto* result : {&first_result, &second_result}) {
        if (result->error) {
            INFO(result->error->describe());
            INFO(result->error->code.value());
            CHECK(result->error->operation == vw::fs::file_operation::replace);
            CHECK(
                (result->error->code == std::errc::permission_denied ||
                 result->error->code == std::errc::device_or_resource_busy)
            );
        }
    }
    const auto read = vw::fs::read_text(path);
    REQUIRE(read);
    CHECK(
        ((first_result.completed > 0 && *read == first) ||
         (second_result.completed > 0 && *read == second))
    );
    CHECK(entries_in(workspace.path()) == 1);
}

TEST_CASE(
    "file readers consume binary batches and expose their position", "[files]"
) {
    STATIC_REQUIRE(std::is_move_constructible_v<vw::fs::file_reader>);
    STATIC_REQUIRE(std::is_move_assignable_v<vw::fs::file_reader>);
    STATIC_REQUIRE_FALSE(std::is_copy_constructible_v<vw::fs::file_reader>);
    STATIC_REQUIRE_FALSE(std::is_copy_assignable_v<vw::fs::file_reader>);
    STATIC_REQUIRE_FALSE(std::is_default_constructible_v<vw::fs::file_reader>);

    const file_workspace workspace;
    const auto path = workspace.path() / "batches.bin";
    std::vector<vw::uint8> original(131079);
    for (std::size_t index = 0; index < original.size(); ++index) {
        original[index] = static_cast<vw::uint8>((index * 37) % 256);
    }
    REQUIRE(vw::fs::write_bytes(path, original));
    auto opened = vw::fs::file_reader::open(path);
    REQUIRE(opened);
    auto reader = std::move(*opened);
    REQUIRE(reader.position());
    CHECK(*reader.position() == 0);
    REQUIRE(reader.size());
    CHECK(*reader.size() == original.size());

    std::array<vw::uint8, 4093> buffer;
    std::vector<vw::uint8> collected;
    for (;;) {
        const auto count = reader.read(buffer);
        REQUIRE(count);
        REQUIRE(*count <= buffer.size());
        if (*count == 0) {
            break;
        }
        collected.insert(collected.end(), buffer.begin(), buffer.begin() + *count);
        REQUIRE(reader.position());
        CHECK(*reader.position() == collected.size());
    }
    CHECK(collected == original);
    const auto eof = reader.read(buffer);
    REQUIRE(eof);
    CHECK(*eof == 0);

    REQUIRE(reader.seek(65533));
    REQUIRE(reader.position());
    CHECK(*reader.position() == 65533);
    const auto count = reader.read(buffer);
    REQUIRE(count);
    REQUIRE(*count > 0);
    CHECK(
        std::ranges::equal(
            std::span{buffer}.first(*count), std::span{original}.subspan(65533, *count)
        )
    );
    REQUIRE(reader.close());
    CHECK(reader.close());
    CHECK_FALSE(reader.read(buffer));
    CHECK_FALSE(reader.seek(0));
    CHECK_FALSE(reader.position());
    CHECK_FALSE(reader.size());
}

TEST_CASE(
    "file readers preserve arbitrary text boundaries and empty reads", "[files]"
) {
    const file_workspace workspace;
    const auto path = workspace.path() / "text.bin";
    const std::string original{"\xef\xbb\xbfline\r\n\xd0\xaf\xe6\x97\xa5\n\0tail", 20};
    REQUIRE(vw::fs::write_text(path, original));
    auto reader = vw::fs::file_reader::open(path);
    REQUIRE(reader);

    const auto empty = reader->read(std::span<char>{});
    REQUIRE(empty);
    CHECK(*empty == 0);
    REQUIRE(reader->position());
    CHECK(*reader->position() == 0);

    std::array<char, 2> buffer;
    std::string collected;
    for (;;) {
        const auto count = reader->read(buffer);
        REQUIRE(count);
        if (*count == 0) {
            break;
        }
        collected.append(buffer.data(), *count);
    }
    CHECK(collected == original);
    REQUIRE(reader->seek(100));
    const auto beyond = reader->read(buffer);
    REQUIRE(beyond);
    CHECK(*beyond == 0);
}

TEST_CASE(
    "file read limits reject oversized contents and allow exact limits", "[files]"
) {
    const file_workspace workspace;
    const auto path = workspace.path() / "limited.bin";
    const std::string text{"abc\0def", 7};
    REQUIRE(vw::fs::write_text(path, text));
    const auto exact = vw::fs::read_text(path, text.size());
    REQUIRE(exact);
    CHECK(*exact == text);
    const auto larger = vw::fs::read_bytes(path, text.size() + 1);
    REQUIRE(larger);
    CHECK(larger->size() == text.size());
    const auto short_text = vw::fs::read_text(path, text.size() - 1);
    REQUIRE_FALSE(short_text);
    CHECK(short_text.error().operation == vw::fs::file_operation::read);
    const auto short_bytes = vw::fs::read_bytes(path, 0);
    REQUIRE_FALSE(short_bytes);
    CHECK(short_bytes.error().operation == vw::fs::file_operation::read);

    REQUIRE(vw::fs::write_text(path, {}));
    const auto empty_text = vw::fs::read_text(path, 0);
    REQUIRE(empty_text);
    CHECK(empty_text->empty());
    const auto empty_bytes = vw::fs::read_bytes(path, 0);
    REQUIRE(empty_bytes);
    CHECK(empty_bytes->empty());
}

TEST_CASE(
    "file writers support overwrite append and exclusive creation", "[files]"
) {
    STATIC_REQUIRE(std::is_move_constructible_v<vw::fs::file_writer>);
    STATIC_REQUIRE(std::is_move_assignable_v<vw::fs::file_writer>);
    STATIC_REQUIRE_FALSE(std::is_copy_constructible_v<vw::fs::file_writer>);
    STATIC_REQUIRE_FALSE(std::is_copy_assignable_v<vw::fs::file_writer>);
    STATIC_REQUIRE_FALSE(std::is_default_constructible_v<vw::fs::file_writer>);

    const file_workspace workspace;
    const auto path = workspace.path() / "writer.txt";
    REQUIRE(vw::fs::write_text(path, "long previous contents"));
    auto writer = vw::fs::file_writer::open(path);
    REQUIRE(writer);
    REQUIRE(writer->write_text("abc"));
    const std::array<vw::uint8, 3> binary{0, 0xfe, 0xff};
    REQUIRE(writer->write(binary));
    REQUIRE(writer->write({}));
    REQUIRE(writer->flush());
    REQUIRE(writer->close());
    CHECK(writer->close());
    CHECK_FALSE(writer->write_text("late"));
    CHECK_FALSE(writer->flush());

    auto append = vw::fs::file_writer::open(path, vw::fs::write_mode::append);
    REQUIRE(append);
    REQUIRE(append->write_text("tail"));
    REQUIRE(append->close());
    const std::vector<vw::uint8> expected{'a', 'b', 'c', 0, 0xfe, 0xff, 't', 'a', 'i', 'l'};
    const auto bytes = vw::fs::read_bytes(path);
    REQUIRE(bytes);
    CHECK(*bytes == expected);

    const auto exclusive = vw::fs::file_writer::open(path, vw::fs::write_mode::create_new);
    REQUIRE_FALSE(exclusive);
    CHECK(exclusive.error().code == std::errc::file_exists);
    REQUIRE(vw::fs::read_bytes(path));
    CHECK(*vw::fs::read_bytes(path) == expected);

    const auto fresh = workspace.path() / "fresh.txt";
    REQUIRE(vw::fs::write_text(fresh, "created", vw::fs::write_mode::create_new));
    REQUIRE(vw::fs::write_text(fresh, " appended", vw::fs::write_mode::append));
    REQUIRE(vw::fs::read_text(fresh));
    CHECK(*vw::fs::read_text(fresh) == "created appended");
    const auto appended = workspace.path() / "append-created.txt";
    REQUIRE(vw::fs::write_text(appended, "created", vw::fs::write_mode::append));
}

TEST_CASE(
    "replacement writers publish only when closed including destructor close", "[files]"
) {
    const file_workspace workspace;
    const auto path = workspace.path() / "replace.txt";
    REQUIRE(vw::fs::write_text(path, "original"));
    {
        auto writer = vw::fs::file_writer::open(path, vw::fs::write_mode::replace);
        REQUIRE(writer);
        REQUIRE(writer->write_text("replacement"));
        REQUIRE(writer->flush());
        const auto before = vw::fs::read_text(path);
        REQUIRE(before);
        CHECK(*before == "original");
        CHECK(entries_in(workspace.path()) == 2);
        REQUIRE(writer->close());
        REQUIRE(writer->close());
        const auto after = vw::fs::read_text(path);
        REQUIRE(after);
        CHECK(*after == "replacement");
        CHECK(entries_in(workspace.path()) == 1);
    }
    {
        auto writer = vw::fs::file_writer::open(path, vw::fs::write_mode::replace);
        REQUIRE(writer);
        REQUIRE(writer->write_text("destructor replacement"));
    }
    const auto after = vw::fs::read_text(path);
    REQUIRE(after);
    CHECK(*after == "destructor replacement");
    CHECK(entries_in(workspace.path()) == 1);
}

TEST_CASE(
    "append writers flush and append after writes from other open handles", "[files]"
) {
    const file_workspace workspace;
    for (const bool existing : {false, true}) {
        const auto path = workspace.path() / (existing ? "existing.txt" : "created.txt");
        if (existing) {
            REQUIRE(vw::fs::write_text(path, "prefix"));
        }
        auto first = vw::fs::file_writer::open(path, vw::fs::write_mode::append);
        REQUIRE(first);
        REQUIRE(first->write_text("A"));
        REQUIRE(first->flush());
        auto second = vw::fs::file_writer::open(path, vw::fs::write_mode::append);
        REQUIRE(second);
        REQUIRE(second->write_text("B"));
        REQUIRE(second->flush());
        REQUIRE(first->write_text("C"));
        REQUIRE(first->flush());
        REQUIRE(second->close());
        REQUIRE(first->close());

        const auto text = vw::fs::read_text(path);
        REQUIRE(text);
        CHECK(*text == (existing ? "prefixABC" : "ABC"));
    }
}

#ifdef _WIN32
TEST_CASE(
    "failed native writes stay failed and never publish replacement contents", "[files]"
) {
    const file_workspace workspace;
    const auto path = workspace.path() / "original.txt";
    REQUIRE(vw::fs::write_text(path, "preserved original"));
    auto writer = vw::fs::file_writer::open(path, vw::fs::write_mode::replace);
    REQUIRE(writer);
    const auto entries = vw::fs::read_directory(workspace.path());
    REQUIRE(entries);
    REQUIRE(entries->size() == 2);
    const auto pending =
        std::ranges::find_if(*entries, [&](const auto& entry) { return entry.path != path; });
    REQUIRE(pending != entries->end());

    std::optional<vw::fs::file_error> failure;
    {
        native_file_lock locked{pending->path};
        REQUIRE(locked.lock());
        const auto written = writer->write_text("must fail");
        REQUIRE_FALSE(written);
        failure = written.error();
        CHECK(failure->operation == vw::fs::file_operation::write);
        CHECK(failure->path == path);
        CHECK(failure->code.value() == ERROR_LOCK_VIOLATION);
        CHECK(failure->code.category() == std::system_category());
        REQUIRE(locked.unlock());
    }

    const auto resumed = writer->write_text("must not resume");
    REQUIRE_FALSE(resumed);
    CHECK(resumed.error().code == failure->code);
    CHECK(resumed.error().operation == failure->operation);
    const auto flushed = writer->flush();
    REQUIRE_FALSE(flushed);
    CHECK(flushed.error().code == failure->code);
    CHECK(flushed.error().operation == failure->operation);
    for (vw::uint32 attempt = 0; attempt < 2; ++attempt) {
        const auto closed = writer->close();
        REQUIRE_FALSE(closed);
        CHECK(closed.error().code == failure->code);
        CHECK(closed.error().operation == failure->operation);
        CHECK(closed.error().path == failure->path);
    }
    const auto original = vw::fs::read_text(path);
    REQUIRE(original);
    CHECK(*original == "preserved original");
    CHECK(entries_in(workspace.path()) == 1);
}
#endif

TEST_CASE(
    "file handles transfer ownership when moved", "[files]"
) {
    const file_workspace workspace;
    const auto first  = workspace.path() / "first.txt";
    const auto second = workspace.path() / "second.txt";
    {
        auto source = vw::fs::file_writer::open(first, vw::fs::write_mode::replace);
        REQUIRE(source);
        REQUIRE(source->write_text("first"));
        auto writer = std::move(*source);
        REQUIRE(writer.write_text(" moved"));
        REQUIRE(source->close());

        auto next = vw::fs::file_writer::open(second, vw::fs::write_mode::replace);
        REQUIRE(next);
        REQUIRE(next->write_text("second"));
        writer = std::move(*next);
        REQUIRE(next->close());
        REQUIRE(vw::fs::read_text(first));
        CHECK(*vw::fs::read_text(first) == "first moved");
        REQUIRE(writer.write_text(" assigned"));
    }
    REQUIRE(vw::fs::read_text(second));
    CHECK(*vw::fs::read_text(second) == "second assigned");
    CHECK(entries_in(workspace.path()) == 2);

    auto source = vw::fs::file_reader::open(first);
    REQUIRE(source);
    auto reader = std::move(*source);
    REQUIRE(source->close());
    std::array<char, 5> buffer;
    const auto count = reader.read(buffer);
    REQUIRE(count);
    CHECK(*count == buffer.size());
    CHECK(std::string_view{buffer.data(), *count} == "first");
    auto next = vw::fs::file_reader::open(second);
    REQUIRE(next);
    reader = std::move(*next);
    REQUIRE(next->close());
    const auto second_count = reader.read(buffer);
    REQUIRE(second_count);
    CHECK(*second_count == buffer.size());
    CHECK(std::string_view{buffer.data(), *second_count} == "secon");
}

TEST_CASE(
    "replacement close caches failure and cleans its temporary file", "[files]"
) {
    const file_workspace workspace;
    const auto destination = workspace.path() / "destination";
    auto writer            = vw::fs::file_writer::open(destination, vw::fs::write_mode::replace);
    REQUIRE(writer);
    REQUIRE(writer->write_text("must not publish"));
    REQUIRE(std::filesystem::create_directory(destination));
    const auto original = destination / "keep.txt";
    REQUIRE(vw::fs::write_text(original, "preserved"));

    const auto first = writer->close();
    REQUIRE_FALSE(first);
    CHECK(first.error().operation == vw::fs::file_operation::replace);
    const auto second = writer->close();
    REQUIRE_FALSE(second);
    CHECK(second.error().operation == first.error().operation);
    CHECK(second.error().code == first.error().code);
    CHECK(second.error().path == first.error().path);
    CHECK(entries_in(workspace.path()) == 1);
    REQUIRE(vw::fs::read_text(original));
    CHECK(*vw::fs::read_text(original) == "preserved");
}

TEST_CASE(
    "directory reads return only immediate entries and retain entry types", "[files]"
) {
    const file_workspace workspace;
    const auto nested = workspace.path() / "nested";
    REQUIRE(vw::fs::create_directory(nested));
    REQUIRE(vw::fs::write_text(workspace.path() / "root.txt", "root"));
    REQUIRE(vw::fs::write_text(workspace.path() / ".hidden", "hidden"));
    REQUIRE(vw::fs::write_text(nested / "child.txt", "child"));

    const auto entries = vw::fs::read_directory(workspace.path());
    REQUIRE(entries);
    REQUIRE(entries->size() == 3);
    std::set<std::filesystem::path> names;
    for (const auto& entry : *entries) {
        CHECK(entry.path.parent_path() == workspace.path());
        names.insert(entry.path.filename());
        CHECK(
            entry.type ==
            (entry.path == nested ?
                 std::filesystem::file_type::directory :
                 std::filesystem::file_type::regular)
        );
    }
    CHECK(names == std::set<std::filesystem::path>{"nested", "root.txt", ".hidden"});
    CHECK_FALSE(vw::fs::read_directory(workspace.path() / "root.txt"));
    CHECK_FALSE(vw::fs::read_directory(workspace.path() / "missing"));
    CHECK_FALSE(vw::fs::read_directory({}));
}

TEST_CASE(
    "directory creation and removal are nonrecursive", "[files]"
) {
    const file_workspace workspace;
    const auto existing_workspace = vw::fs::create_directory(workspace.path());
    REQUIRE(existing_workspace);
    CHECK_FALSE(*existing_workspace);
    const auto existing_root = vw::fs::create_directory(workspace.path().root_path());
    REQUIRE(existing_root);
    CHECK_FALSE(*existing_root);
    const auto directory = workspace.path() / "directory";
    const auto created   = vw::fs::create_directory(directory);
    REQUIRE(created);
    CHECK(*created);
    const auto repeated = vw::fs::create_directory(directory);
    REQUIRE(repeated);
    CHECK_FALSE(*repeated);
    CHECK_FALSE(vw::fs::create_directory(workspace.path() / "missing" / "child"));
    CHECK_FALSE(std::filesystem::exists(workspace.path() / "missing"));

    const auto child = directory / "child.txt";
    REQUIRE(vw::fs::write_text(child, "keep"));
    CHECK_FALSE(vw::fs::create_directory(child));
    CHECK_FALSE(vw::fs::remove(directory));
    REQUIRE(vw::fs::read_text(child));
    CHECK(*vw::fs::read_text(child) == "keep");
    const auto removed_file = vw::fs::remove(child);
    REQUIRE(removed_file);
    CHECK(*removed_file);
    const auto removed_directory = vw::fs::remove(directory);
    REQUIRE(removed_directory);
    CHECK(*removed_directory);
    const auto removed_again = vw::fs::remove(directory);
    REQUIRE(removed_again);
    CHECK_FALSE(*removed_again);
}

TEST_CASE(
    "file status distinguishes absent entries files and directories", "[files]"
) {
    const file_workspace workspace;
    const auto path   = workspace.path() / "file.txt";
    const auto absent = vw::fs::exists(path);
    REQUIRE(absent);
    CHECK_FALSE(*absent);
    const auto absent_status = vw::fs::status(path);
    REQUIRE(absent_status);
    CHECK(absent_status->type() == std::filesystem::file_type::not_found);

    REQUIRE(vw::fs::write_text(path, "abc"));
    const auto present = vw::fs::exists(path);
    REQUIRE(present);
    CHECK(*present);
    const auto file_status = vw::fs::status(path);
    REQUIRE(file_status);
    CHECK(file_status->type() == std::filesystem::file_type::regular);
    const auto size = vw::fs::file_size(path);
    REQUIRE(size);
    CHECK(*size == 3);
    const auto directory_status = vw::fs::status(workspace.path());
    REQUIRE(directory_status);
    CHECK(directory_status->type() == std::filesystem::file_type::directory);
    CHECK_FALSE(vw::fs::file_size(workspace.path()));
    CHECK_FALSE(vw::fs::file_size(workspace.path() / "absent"));
    CHECK_FALSE(vw::fs::status({}));
    CHECK_FALSE(vw::fs::exists({}));
}

TEST_CASE(
    "copy and rename refuse existing destinations without changing contents", "[files]"
) {
    const file_workspace workspace;
    const auto source   = workspace.path() / "source.txt";
    const auto copied   = workspace.path() / "copied.txt";
    const auto occupied = workspace.path() / "occupied.txt";
    const auto renamed  = workspace.path() / "renamed.txt";
    REQUIRE(vw::fs::write_text(source, "source"));
    REQUIRE(vw::fs::write_text(occupied, "occupied"));
    REQUIRE(vw::fs::copy_file(source, copied));
    REQUIRE(vw::fs::read_text(source));
    REQUIRE(vw::fs::read_text(copied));
    CHECK(*vw::fs::read_text(source) == "source");
    CHECK(*vw::fs::read_text(copied) == "source");

    const auto copy_conflict = vw::fs::copy_file(source, occupied);
    REQUIRE_FALSE(copy_conflict);
    CHECK(copy_conflict.error().path == source);
    CHECK(copy_conflict.error().destination == occupied);
    CHECK_FALSE(copy_conflict.error().describe().empty());
    const auto rename_conflict = vw::fs::rename(source, occupied);
    REQUIRE_FALSE(rename_conflict);
    CHECK(rename_conflict.error().path == source);
    CHECK(rename_conflict.error().destination == occupied);
    REQUIRE(vw::fs::read_text(source));
    REQUIRE(vw::fs::read_text(occupied));
    CHECK(*vw::fs::read_text(source) == "source");
    CHECK(*vw::fs::read_text(occupied) == "occupied");

    REQUIRE(vw::fs::rename(source, renamed));
    const auto source_exists = vw::fs::exists(source);
    REQUIRE(source_exists);
    CHECK_FALSE(*source_exists);
    REQUIRE(vw::fs::read_text(renamed));
    CHECK(*vw::fs::read_text(renamed) == "source");
    CHECK_FALSE(vw::fs::copy_file(source, workspace.path() / "missing-copy"));
    CHECK_FALSE(vw::fs::rename(source, workspace.path() / "missing-rename"));
}

TEST_CASE(
    "filesystem operations reject embedded null paths without modifying their prefix", "[files]"
) {
    const file_workspace workspace;
    const auto original = workspace.path() / "original.txt";
    REQUIRE(vw::fs::write_text(original, "preserve"));
    auto native = original.native();
    native.push_back(std::filesystem::path::value_type{});
    native += std::filesystem::path{"suffix"}.native();
    const std::filesystem::path invalid{native};

    CHECK_FALSE(vw::fs::file_reader::open(invalid));
    CHECK_FALSE(vw::fs::file_writer::open(invalid, vw::fs::write_mode::append));
    CHECK_FALSE(vw::fs::file_writer::open(invalid, vw::fs::write_mode::create_new));
    CHECK_FALSE(vw::fs::read_directory(invalid));
    CHECK_FALSE(vw::fs::create_directory(invalid));
    CHECK_FALSE(vw::fs::exists(invalid));
    CHECK_FALSE(vw::fs::status(invalid));
    CHECK_FALSE(vw::fs::file_size(invalid));
    CHECK_FALSE(vw::fs::remove(invalid));
    CHECK_FALSE(vw::fs::copy_file(invalid, workspace.path() / "copy.txt"));
    CHECK_FALSE(vw::fs::copy_file(original, invalid));
    CHECK_FALSE(vw::fs::rename(invalid, workspace.path() / "rename.txt"));
    CHECK_FALSE(vw::fs::rename(original, invalid));
    const auto preserved = vw::fs::read_text(original);
    REQUIRE(preserved);
    CHECK(*preserved == "preserve");
    CHECK(entries_in(workspace.path()) == 1);
}

TEST_CASE(
    "file operations preserve symlink entries and never overwrite their targets", "[files]"
) {
    const file_workspace workspace;
    const auto source   = workspace.path() / "source.txt";
    const auto target   = workspace.path() / "target.txt";
    const auto missing  = workspace.path() / "missing.txt";
    const auto link     = workspace.path() / "link.txt";
    const auto dangling = workspace.path() / "dangling.txt";
    REQUIRE(vw::fs::write_text(source, "copy source"));
    REQUIRE(vw::fs::write_text(target, "target value"));
    const auto make_link =
        [](const std::filesystem::path& referent,
           const std::filesystem::path& entry) -> std::error_code {
#ifdef _WIN32
        if (!CreateSymbolicLinkW(
                entry.c_str(), referent.c_str(), SYMBOLIC_LINK_FLAG_ALLOW_UNPRIVILEGED_CREATE
            )) {
            return {static_cast<vw::int32>(GetLastError()), std::system_category()};
        }
        return {};
#else
        std::error_code error;
        std::filesystem::create_symlink(referent, entry, error);
        return error;
#endif
    };
    const auto created = make_link(target, link);
    bool unavailable   =                                  //
        created == std::errc::permission_denied ||        //
        created == std::errc::operation_not_permitted ||  //
        created == std::errc::operation_not_supported;
#ifdef _WIN32
    unavailable = unavailable || created.value() == ERROR_PRIVILEGE_NOT_HELD;
#endif
    if (unavailable) {
        SKIP(std::format("symlink creation is unavailable: {}", created.message()));
    }
    REQUIRE_FALSE(created);
    REQUIRE_FALSE(make_link(missing, dangling));

    for (const auto& entry : {link, dangling}) {
        const auto present = vw::fs::exists(entry);
        REQUIRE(present);
        CHECK(*present);
        const auto type = vw::fs::status(entry);
        REQUIRE(type);
        CHECK(type->type() == std::filesystem::file_type::symlink);
        const auto exclusive = vw::fs::file_writer::open(entry, vw::fs::write_mode::create_new);
        REQUIRE_FALSE(exclusive);
    }
    const auto entries = vw::fs::read_directory(workspace.path());
    REQUIRE(entries);
    REQUIRE(entries->size() == 4);
    for (const auto& entry : *entries) {
        CHECK(
            entry.type ==
            (entry.path == link || entry.path == dangling ?
                 std::filesystem::file_type::symlink :
                 std::filesystem::file_type::regular)
        );
    }

    const auto size = vw::fs::file_size(link);
    REQUIRE(size);
    CHECK(*size == 12);
    CHECK_FALSE(vw::fs::file_size(dangling));
    auto reader = vw::fs::file_reader::open(link);
    REQUIRE(reader);
    std::array<char, 3> buffer;
    std::string text;
    for (;;) {
        const auto count = reader->read(buffer);
        REQUIRE(count);
        if (*count == 0) {
            break;
        }
        text.append(buffer.data(), *count);
    }
    CHECK(text == "target value");
    REQUIRE(reader->close());
    CHECK_FALSE(vw::fs::file_reader::open(dangling));

    for (const auto& destination : {link, dangling}) {
        const auto copied = vw::fs::copy_file(source, destination);
        REQUIRE_FALSE(copied);
        CHECK(copied.error().destination == destination);
        const auto renamed = vw::fs::rename(source, destination);
        REQUIRE_FALSE(renamed);
        CHECK(renamed.error().destination == destination);
        const auto source_text = vw::fs::read_text(source);
        REQUIRE(source_text);
        CHECK(*source_text == "copy source");
        const auto target_text = vw::fs::read_text(target);
        REQUIRE(target_text);
        CHECK(*target_text == "target value");
        const auto missing_exists = vw::fs::exists(missing);
        REQUIRE(missing_exists);
        CHECK_FALSE(*missing_exists);
    }

    const auto removed_link = vw::fs::remove(link);
    REQUIRE(removed_link);
    CHECK(*removed_link);
    const auto removed_dangling = vw::fs::remove(dangling);
    REQUIRE(removed_dangling);
    CHECK(*removed_dangling);
    const auto target_text = vw::fs::read_text(target);
    REQUIRE(target_text);
    CHECK(*target_text == "target value");
    const auto missing_exists = vw::fs::exists(missing);
    REQUIRE(missing_exists);
    CHECK_FALSE(*missing_exists);
    CHECK(entries_in(workspace.path()) == 2);
}

TEST_CASE(
    "a random access file reads and writes at offsets and resizes", "[core][fs]"
) {
    const vw::testing::scratch_directory scratch{"random-file"};
    const auto path = scratch.path() / "pages.bin";
    const std::vector<vw::uint8> bytes{1, 2, 3, 4};
    {
        auto file = vw::fs::random_file::open(path);
        REQUIRE(file);
        REQUIRE(file->size() == 0U);
        REQUIRE(file->write_at(10, bytes));
        REQUIRE(file->flush());
        REQUIRE(file->size() == 14U);
        std::vector<vw::uint8> found(6, 9);
        REQUIRE(file->read_at(9, found) == 5U);
        REQUIRE(found == std::vector<vw::uint8>{0, 1, 2, 3, 4, 9});
        REQUIRE(file->read_at(40, found) == 0U);
    }
    auto file = vw::fs::random_file::open(path);
    REQUIRE(file);
    REQUIRE(file->size() == 14U);
    REQUIRE(file->resize(12));
    std::vector<vw::uint8> tail(2);
    REQUIRE(file->read_at(10, tail) == 2U);
    REQUIRE(tail == std::vector<vw::uint8>{1, 2});
    REQUIRE(file->size() == 12U);
    REQUIRE_FALSE(vw::fs::random_file::open(scratch.path() / "missing" / "x"));
}
