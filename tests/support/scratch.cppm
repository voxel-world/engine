export module vw.testing.scratch;

import std;

import vw.core;

export namespace vw::testing {

class scratch_directory final {
public:
    explicit scratch_directory(
        std::string_view label
    ) {
        const auto base = std::filesystem::temp_directory_path() / "vw-tests";
        std::filesystem::create_directories(base);
        std::random_device entropy;
        std::mt19937_64 names{(uint64{entropy()} << 32U) ^ uint64{entropy()}};
        for (int32 attempt = 0; attempt < max_attempts; ++attempt) {
            auto candidate = base / std::format("{}-{:016x}", label, names());
            if (std::filesystem::create_directory(candidate)) {
                path_ = std::move(candidate);
                return;
            }
        }
        throw std::runtime_error{std::format("no free scratch directory for '{}'", label)};
    }

    ~scratch_directory() {
        std::error_code ignored;
        std::filesystem::remove_all(path_, ignored);
    }

    scratch_directory(const scratch_directory&)                    = delete;
    auto operator=(const scratch_directory&) -> scratch_directory& = delete;

    [[nodiscard]] auto path() const -> const std::filesystem::path& {
        return path_;
    }

private:
    static constexpr int32 max_attempts = 16;

    std::filesystem::path path_;
};

}  // namespace vw::testing
