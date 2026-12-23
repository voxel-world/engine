export module vw.world.content:storage.chunk_codec;

import std;

import vw.core;
import :storage.format;
import :light.field;
import :grid.cover_layer;

export namespace vw::content {

enum class stored_chunk_kind : uint8 {
    uniform = 1,
    data    = 2,
};

struct uniform_chunk {
    voxel value{};
    voxel_state state{};
    std::optional<uint8> sky{};

    auto operator==(const uniform_chunk&) const -> bool = default;
};

struct encoded_chunk {
    stored_chunk_kind kind = stored_chunk_kind::data;
    uniform_chunk uniform{};
    std::vector<uint8> frame{};

    auto operator==(const encoded_chunk&) const -> bool = default;
};

inline constexpr int32 default_chunk_compression = 9;

struct chunk_source {
    model_view voxels{};
    const light_field* sky   = nullptr;
    const cover_layer* cover = nullptr;
    std::span<const fixture_record> fixtures{};
    int32 compression_level = default_chunk_compression;
};

struct decoded_chunk {
    model_draft voxels;
    std::optional<light_field> sky{};
    cover_layer cover{};
    std::vector<fixture_record> fixtures{};
};

inline constexpr uint64 chunk_frame_limit = 4ULL * 1024ULL * 1024ULL;

[[nodiscard]] auto encode_chunk(const chunk_source& source)
    -> std::expected<encoded_chunk, store_error>;

[[nodiscard]] auto decode_chunk(const encoded_chunk& source, int32 world_units_per_voxel)
    -> std::expected<decoded_chunk, store_error>;

}  // namespace vw::content
