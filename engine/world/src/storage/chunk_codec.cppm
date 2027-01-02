export module vw.world.content:storage.chunk_codec;

import std;

import vw.core;
import :storage.format;
import :grid.cover_layer;

export namespace vw::content {

enum class stored_chunk_kind : uint8 {
    uniform = 1,
    data    = 2,
};

struct uniform_chunk {
    voxel value{};
    voxel_state state{};

    auto operator==(const uniform_chunk&) const -> bool = default;
};

struct encoded_chunk {
    stored_chunk_kind kind = stored_chunk_kind::data;
    uniform_chunk uniform{};
    std::vector<uint8> frame{};

    auto operator==(const encoded_chunk&) const -> bool = default;
};

inline constexpr int32 default_chunk_compression = 9;

struct raw_chunk_section {
    uint32 tag = 0;
    std::vector<uint8> bytes{};

    auto operator==(const raw_chunk_section&) const -> bool = default;
};

struct chunk_source {
    model_view voxels{};
    const cover_layer* cover = nullptr;
    std::span<const fixture_record> fixtures{};
    int32 compression_level = default_chunk_compression;
    std::span<const raw_chunk_section> other_sections{};
};

struct decoded_chunk {
    model_draft voxels;
    cover_layer cover{};
    std::vector<fixture_record> fixtures{};
    std::vector<raw_chunk_section> other_sections{};

    [[nodiscard]] auto source() const& -> chunk_source;
    auto source() const&& -> chunk_source = delete;
};

inline constexpr uint64 chunk_frame_limit = 4ULL * 1024ULL * 1024ULL;

[[nodiscard]] auto encode_chunk(const chunk_source& source)
    -> std::expected<encoded_chunk, store_error>;

[[nodiscard]] auto decode_chunk(const encoded_chunk& source, int32 world_units_per_voxel)
    -> std::expected<decoded_chunk, store_error>;

}  // namespace vw::content
