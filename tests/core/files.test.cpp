#include <catch2/catch_test_macros.hpp>

import std;
import vw.core;

namespace {

class file_workspace final {
public:
    file_workspace() {
        static std::atomic<vw::uint64> sequence{};
        const auto clock = std::chrono::steady_clock::now().time_since_epoch().count();
        path_            = std::filesystem::temp_directory_path() /
            std::format("vw-files-{}-{}", clock, sequence.fetch_add(1));
        REQUIRE(std::filesystem::create_directory(path_));
    }

    ~file_workspace() {
        std::error_code ignored;
        std::filesystem::remove_all(path_, ignored);
    }

    [[nodiscard]] auto path() const -> const std::filesystem::path& {
        return path_;
    }

private:
    std::filesystem::path path_;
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
    CHECK_FALSE(vw::fs::describe(read.error()).empty());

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
            INFO(vw::fs::describe(*result->error));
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
