export module vw.core:compress;

import std;

import :types;

export namespace vw::compress {

enum class compress_error : uint8 {
    failed,
    malformed,
    too_large,
};

inline constexpr int32 default_level = 3;

[[nodiscard]] auto compress_bytes(std::span<const uint8> input, int32 level = default_level)
    -> std::expected<std::vector<uint8>, compress_error>;

[[nodiscard]] auto decompress_bytes(std::span<const uint8> input, uint64 max_bytes)
    -> std::expected<std::vector<uint8>, compress_error>;

[[nodiscard]] auto describe(compress_error error) -> std::string_view;

}  // namespace vw::compress
