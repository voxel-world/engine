module;

#include <zstd.h>

module vw.core;

import std;

namespace vw::compress {

namespace {

struct compress_context_release {
    auto operator()(
        ZSTD_CCtx* context
    ) const -> void {
        ZSTD_freeCCtx(context);
    }
};

struct decompress_context_release {
    auto operator()(
        ZSTD_DCtx* context
    ) const -> void {
        ZSTD_freeDCtx(context);
    }
};

auto compress_context() -> ZSTD_CCtx* {
    thread_local std::unique_ptr<ZSTD_CCtx, compress_context_release> context{ZSTD_createCCtx()};
    return context.get();
}

auto decompress_context() -> ZSTD_DCtx* {
    thread_local std::unique_ptr<ZSTD_DCtx, decompress_context_release> context{ZSTD_createDCtx()};
    return context.get();
}

}  // namespace

auto compress_bytes(
    std::span<const uint8> input, int32 level
) -> std::expected<std::vector<uint8>, compress_error> {
    auto* context = compress_context();
    if (context == nullptr) {
        return std::unexpected(compress_error::failed);
    }
    std::vector<uint8> output(ZSTD_compressBound(input.size()));
    const std::size_t written =
        ZSTD_compressCCtx(context, output.data(), output.size(), input.data(), input.size(), level);
    if (ZSTD_isError(written) != 0U) {
        return std::unexpected(compress_error::failed);
    }
    output.resize(written);
    output.shrink_to_fit();
    return output;
}

auto decompress_bytes(
    std::span<const uint8> input, uint64 max_bytes
) -> std::expected<std::vector<uint8>, compress_error> {
    const unsigned long long declared = ZSTD_getFrameContentSize(input.data(), input.size());
    if (declared == ZSTD_CONTENTSIZE_ERROR || declared == ZSTD_CONTENTSIZE_UNKNOWN) {
        return std::unexpected(compress_error::malformed);
    }
    if (declared > max_bytes) {
        return std::unexpected(compress_error::too_large);
    }
    auto* context = decompress_context();
    if (context == nullptr) {
        return std::unexpected(compress_error::failed);
    }
    std::vector<uint8> output(static_cast<std::size_t>(declared));
    const std::size_t read =
        ZSTD_decompressDCtx(context, output.data(), output.size(), input.data(), input.size());
    if (ZSTD_isError(read) != 0U || read != output.size()) {
        return std::unexpected(compress_error::malformed);
    }
    return output;
}

auto describe(
    compress_error error
) -> std::string_view {
    switch (error) {
        case compress_error::failed:
            return "compression failed";
        case compress_error::malformed:
            return "compressed data is malformed";
        case compress_error::too_large:
            return "compressed data declares more bytes than allowed";
    }
    return "unknown compression error";
}

}  // namespace vw::compress
