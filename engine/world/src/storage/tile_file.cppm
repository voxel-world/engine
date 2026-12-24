export module vw.world.content:storage.tile_file;

import std;

import vw.core;
import :storage.format;
import :storage.chunk_codec;
import :storage.pages;
import :storage.tile_index;
import :light.top_map;

export namespace vw::content {

class tile_device {
public:
    virtual ~tile_device() = default;

    [[nodiscard]] virtual auto size() const -> std::expected<uint64, store_error> = 0;
    [[nodiscard]] virtual auto read_at(uint64 offset, std::span<uint8> out) const
        -> std::expected<void, store_error> = 0;
    [[nodiscard]] virtual auto write_at(uint64 offset, std::span<const uint8> bytes)
        -> std::expected<void, store_error>                              = 0;
    [[nodiscard]] virtual auto flush() -> std::expected<void, store_error> = 0;
    [[nodiscard]] virtual auto resize(uint64 size) -> std::expected<void, store_error> = 0;
};

class memory_tile_device final : public tile_device {
public:
    memory_tile_device() = default;
    explicit memory_tile_device(std::vector<uint8> bytes);

    [[nodiscard]] auto size() const -> std::expected<uint64, store_error> override;
    [[nodiscard]] auto read_at(uint64 offset, std::span<uint8> out) const
        -> std::expected<void, store_error> override;
    [[nodiscard]] auto write_at(uint64 offset, std::span<const uint8> bytes)
        -> std::expected<void, store_error> override;
    [[nodiscard]] auto flush() -> std::expected<void, store_error> override;
    [[nodiscard]] auto resize(uint64 size) -> std::expected<void, store_error> override;

    [[nodiscard]] auto bytes() const -> const std::vector<uint8>& {
        return bytes_;
    }

private:
    std::vector<uint8> bytes_;
};

class disk_tile_device final : public tile_device {
public:
    explicit disk_tile_device(fs::random_file file);

    [[nodiscard]] auto size() const -> std::expected<uint64, store_error> override;
    [[nodiscard]] auto read_at(uint64 offset, std::span<uint8> out) const
        -> std::expected<void, store_error> override;
    [[nodiscard]] auto write_at(uint64 offset, std::span<const uint8> bytes)
        -> std::expected<void, store_error> override;
    [[nodiscard]] auto flush() -> std::expected<void, store_error> override;
    [[nodiscard]] auto resize(uint64 size) -> std::expected<void, store_error> override;

private:
    fs::random_file file_;
};

class column_data {
public:
    column_data(stored_column layout, std::vector<uint8> bytes);

    [[nodiscard]] auto find(int32 level) const -> std::optional<encoded_chunk>;
    [[nodiscard]] auto top_bytes() const -> std::span<const uint8>;
    [[nodiscard]] auto tops() const -> std::expected<top_map, store_error>;

    [[nodiscard]] auto layout() const -> const stored_column& {
        return layout_;
    }

private:
    stored_column layout_;
    std::vector<uint8> bytes_;
};

class tile_change {
public:
    auto put(uint16 slot, encoded_chunk chunk) -> void;
    auto erase(uint16 slot) -> void;
    auto put_tops(int32 lx, int32 lz, std::vector<uint8> encoded) -> void;
    auto set_regions(std::optional<region_raster> regions) -> void;
    auto put_section(raw_tile_section section) -> void;

    [[nodiscard]] auto chunks() const -> const std::map<uint16, std::optional<encoded_chunk>>& {
        return chunks_;
    }

private:
    friend class tile_file;

    std::map<uint16, std::optional<encoded_chunk>> chunks_;
    std::map<std::size_t, std::vector<uint8>> tops_;
    std::optional<std::optional<region_raster>> regions_;
    std::vector<raw_tile_section> sections_;
};

// см. docs/architecture/world.md#файл-тайла
class tile_file {
public:
    using index_ptr = std::shared_ptr<const tile_index>;

    [[nodiscard]] static auto open(std::unique_ptr<tile_device> device, tile_coord tile)
        -> std::expected<tile_file, store_error>;

    [[nodiscard]] auto index() const -> const index_ptr& {
        return index_;
    }

    [[nodiscard]] auto read_column(int32 lx, int32 lz) const
        -> std::expected<column_data, store_error>;
    [[nodiscard]] auto commit(const tile_change& change, std::vector<catalog_entry> catalogs)
        -> std::expected<index_ptr, store_error>;

    [[nodiscard]] auto file_bytes() const -> uint64;
    [[nodiscard]] auto written_bytes() const -> uint64 {
        return written_;
    }

    [[nodiscard]] auto pages() const -> const page_allocator& {
        return pages_;
    }

private:
    tile_file(std::unique_ptr<tile_device> device, tile_coord tile);

    [[nodiscard]] auto adopt_(const tile_root& root) -> std::expected<void, store_error>;
    [[nodiscard]] auto read_column_(const stored_column& column) const
        -> std::expected<column_data, store_error>;

    std::unique_ptr<tile_device> device_;
    tile_coord tile_{};
    index_ptr index_;
    page_allocator pages_{tile_head_pages};
    uint64 written_ = 0;
    bool broken_    = false;
};

}  // namespace vw::content
