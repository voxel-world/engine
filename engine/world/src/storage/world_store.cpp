module vw.world.content;

import std;
import vw.core;

namespace vw::content {

namespace {

constexpr uint64 tile_read_limit = 512ULL * 1024ULL * 1024ULL;

auto version_text(
    uint16 major, uint16 minor
) -> std::string {
    return std::format("{}.{}", major, minor);
}

auto parse_version(
    std::string_view text
) -> std::optional<std::pair<uint16, uint16>> {
    const auto dot = text.find('.');
    if (dot == std::string_view::npos) {
        return std::nullopt;
    }
    uint16 major     = 0;
    uint16 minor     = 0;
    const auto* end  = text.data() + text.size();
    const auto first = std::from_chars(text.data(), text.data() + dot, major);
    const auto last  = std::from_chars(text.data() + dot + 1, end, minor);
    if (first.ec != std::errc{} || first.ptr != text.data() + dot || last.ec != std::errc{} ||
        last.ptr != end) {
        return std::nullopt;
    }
    return std::pair{major, minor};
}

}  // namespace

auto catalog_versions::engine_defaults() -> catalog_versions {
    catalog_versions made;
    made.set(color_catalog_name, color_catalog_version);
    made.set(material_catalog_name, material_catalog_version);
    return made;
}

auto catalog_versions::set(
    std::string_view name, catalog_version version
) -> void {
    const auto found = std::ranges::find(entries_, name, &catalog_entry::name);
    if (found != entries_.end()) {
        found->version = version;
        return;
    }
    entries_.push_back({.name = std::string{name}, .version = version});
}

auto catalog_versions::find(
    std::string_view name
) const -> std::optional<catalog_version> {
    const auto found = std::ranges::find(entries_, name, &catalog_entry::name);
    return found != entries_.end() ? std::optional{found->version} : std::nullopt;
}

auto catalog_versions::entries() const -> std::span<const catalog_entry> {
    return entries_;
}

auto catalog_versions::check(
    std::span<const catalog_entry> stored
) const -> std::expected<void, store_error> {
    for (const auto& entry : stored) {
        const auto current = find(entry.name);
        if (current && !can_read(entry.version, *current)) {
            return std::unexpected(store_error::incompatible_catalog);
        }
    }
    return {};
}

auto catalog_versions::for_write(
    std::span<const catalog_entry> stored
) const -> std::vector<catalog_entry> {
    std::vector<catalog_entry> written = entries_;
    for (const auto& entry : stored) {
        if (!find(entry.name)) {
            written.push_back(entry);
        }
    }
    return written;
}

auto dump_world_manifest(
    const world_manifest& manifest
) -> std::string {
    json::object generator;
    generator.set("name", json::value{manifest.generator});
    generator.set("settings", manifest.generator_settings);
    json::object root;
    root.set("format", json::value{version_text(manifest.format.major, manifest.format.minor)});
    root.set("generator", json::value{std::move(generator)});
    return json::dump(json::value{std::move(root)}, {.indent = 2});
}

auto parse_world_manifest(
    std::string_view text
) -> std::expected<world_manifest, store_error> {
    auto parsed = json::parse(text);
    if (!parsed) {
        return std::unexpected(store_error::malformed);
    }
    const auto* format = parsed->find("format");
    if (format == nullptr || format->as_string() == nullptr) {
        return std::unexpected(store_error::malformed);
    }
    const auto version = parse_version(*format->as_string());
    if (!version) {
        return std::unexpected(store_error::malformed);
    }
    world_manifest manifest;
    manifest.format = {version->first, version->second};
    if (manifest.format.major != tile_format_current.major) {
        return std::unexpected(store_error::foreign_version);
    }
    if (const auto* generator = parsed->find("generator"); generator != nullptr) {
        if (const auto* name = generator->find("name"); name != nullptr && name->as_string()) {
            manifest.generator = *name->as_string();
        }
        if (const auto* settings = generator->find("settings"); settings != nullptr) {
            manifest.generator_settings = *settings;
        }
    }
    return manifest;
}

auto tile_file_name(
    tile_coord tile
) -> std::string {
    return std::format("{}.{}.vwt", tile.x, tile.y);
}

struct world_store::state {
    struct cached_tile {
        tile_ptr image;
        uint64 used = 0;
    };

    world_manifest manifest;
    catalog_versions catalogs;
    std::filesystem::path root;
    bool disk               = false;
    std::size_t cache_tiles = world_store::default_cache_tiles;

    mutable std::mutex mutex;
    std::unordered_map<tile_coord, cached_tile> cache;
    std::unordered_map<tile_coord, std::shared_ptr<std::mutex>> writers;
    struct held_writes {
        uint32 count = 0;
        std::vector<std::function<void()>> waiting;
    };
    std::unordered_map<tile_coord, held_writes> write_holds;
    uint64 clock = 0;
    world_store_stats stats;

    [[nodiscard]] auto tile_path(
        tile_coord tile
    ) const -> std::filesystem::path {
        return root / std::filesystem::path{world_tiles_folder} / tile_file_name(tile);
    }

    auto remember(
        tile_coord tile, tile_ptr image
    ) -> void {
        cache[tile] = {.image = std::move(image), .used = ++clock};
        trim(tile);
    }

    auto trim(
        std::optional<tile_coord> keep
    ) -> void {
        while (disk && cache.size() > cache_tiles) {
            auto oldest = cache.end();
            for (auto it = cache.begin(); it != cache.end(); ++it) {
                if ((!keep || it->first != *keep) &&
                    (oldest == cache.end() || it->second.used < oldest->second.used)) {
                    oldest = it;
                }
            }
            if (oldest == cache.end()) {
                return;
            }
            cache.erase(oldest);
        }
    }

    [[nodiscard]] auto writer(
        tile_coord tile
    ) -> std::shared_ptr<std::mutex> {
        const std::scoped_lock lock{mutex};
        auto& held = writers[tile];
        if (!held) {
            held = std::make_shared<std::mutex>();
        }
        return held;
    }

    [[nodiscard]] auto read_from_disk(
        tile_coord tile
    ) -> std::expected<tile_ptr, store_error> {
        const auto path   = tile_path(tile);
        const auto exists = fs::exists(path);
        if (!exists) {
            return std::unexpected(store_error::io);
        }
        if (!*exists) {
            return tile_ptr{};
        }
        auto bytes = fs::read_bytes(path, tile_read_limit);
        if (!bytes) {
            return std::unexpected(store_error::io);
        }
        auto image = read_tile_image(*bytes);
        if (!image) {
            return std::unexpected(image.error());
        }
        if (image->coord != tile) {
            return std::unexpected(store_error::malformed);
        }
        if (auto checked = catalogs.check(image->catalogs); !checked) {
            return std::unexpected(checked.error());
        }
        return std::make_shared<const tile_image>(std::move(*image));
    }

    [[nodiscard]] auto load_held(
        tile_coord tile
    ) -> std::expected<tile_ptr, store_error> {
        {
            const std::scoped_lock lock{mutex};
            const auto found = cache.find(tile);
            if (found != cache.end()) {
                found->second.used = ++clock;
                return found->second.image;
            }
            if (!disk) {
                return tile_ptr{};
            }
        }
        auto read = read_from_disk(tile);
        if (read && *read) {
            const std::scoped_lock lock{mutex};
            ++stats.tiles_read;
            remember(tile, *read);
        }
        return read;
    }
};

world_store::world_store(
    std::unique_ptr<state> held
)
    : state_{std::move(held)} {}

world_store::~world_store() = default;

auto world_store::in_memory(
    world_manifest manifest, catalog_versions catalogs
) -> std::shared_ptr<world_store> {
    auto held      = std::make_unique<state>();
    held->manifest = std::move(manifest);
    held->catalogs = std::move(catalogs);
    return std::shared_ptr<world_store>{new world_store{std::move(held)}};
}

auto world_store::create_on_disk(
    std::filesystem::path root, world_manifest manifest, catalog_versions catalogs
) -> std::expected<std::shared_ptr<world_store>, store_error> {
    const auto tiles = root / std::filesystem::path{world_tiles_folder};
    for (const auto& folder : {root, tiles}) {
        const auto present = fs::exists(folder);
        if (!present) {
            return std::unexpected(store_error::io);
        }
        if (!*present && !fs::create_directory(folder)) {
            return std::unexpected(store_error::io);
        }
    }
    const auto manifest_path = root / std::filesystem::path{world_manifest_file};
    if (!fs::write_text(manifest_path, dump_world_manifest(manifest), fs::write_mode::replace)) {
        return std::unexpected(store_error::io);
    }
    auto held      = std::make_unique<state>();
    held->manifest = std::move(manifest);
    held->catalogs = std::move(catalogs);
    held->root     = std::move(root);
    held->disk     = true;
    return std::shared_ptr<world_store>{new world_store{std::move(held)}};
}

auto world_store::open_on_disk(
    std::filesystem::path root, catalog_versions catalogs
) -> std::expected<std::shared_ptr<world_store>, store_error> {
    const auto manifest_path = root / std::filesystem::path{world_manifest_file};
    const auto present       = fs::exists(manifest_path);
    if (!present) {
        return std::unexpected(store_error::io);
    }
    if (!*present) {
        return std::unexpected(store_error::missing_world);
    }
    const auto text = fs::read_text(manifest_path, 1024ULL * 1024ULL);
    if (!text) {
        return std::unexpected(store_error::io);
    }
    auto manifest = parse_world_manifest(*text);
    if (!manifest) {
        return std::unexpected(manifest.error());
    }
    const auto tiles = root / std::filesystem::path{world_tiles_folder};
    if (const auto has_tiles = fs::exists(tiles); has_tiles && !*has_tiles) {
        if (!fs::create_directory(tiles)) {
            return std::unexpected(store_error::io);
        }
    }
    auto held      = std::make_unique<state>();
    held->manifest = std::move(*manifest);
    held->catalogs = std::move(catalogs);
    held->root     = std::move(root);
    held->disk     = true;
    return std::shared_ptr<world_store>{new world_store{std::move(held)}};
}

auto world_store::manifest() const -> const world_manifest& {
    return state_->manifest;
}

auto world_store::on_disk() const -> bool {
    return state_->disk;
}

auto world_store::root() const -> const std::filesystem::path& {
    return state_->root;
}

auto world_store::catalogs() const -> const catalog_versions& {
    return state_->catalogs;
}

auto world_store::load_tile(
    tile_coord tile
) -> std::expected<tile_ptr, store_error> {
    {
        const std::scoped_lock lock{state_->mutex};
        const auto found = state_->cache.find(tile);
        if (found != state_->cache.end()) {
            found->second.used = ++state_->clock;
            return found->second.image;
        }
        if (!state_->disk) {
            return tile_ptr{};
        }
    }
    const auto writer = state_->writer(tile);
    const std::scoped_lock write_lock{*writer};
    return state_->load_held(tile);
}

auto world_store::update_tile(
    tile_coord tile, const std::function<void(tile_image&)>& change
) -> std::expected<tile_ptr, store_error> {
    const auto writer = state_->writer(tile);
    const std::scoped_lock write_lock{*writer};
    auto current = state_->load_held(tile);
    if (!current) {
        return std::unexpected(current.error());
    }
    tile_image next = *current ? **current : tile_image{.coord = tile};
    change(next);
    next.coord    = tile;
    next.version  = tile_format_current;
    next.catalogs = state_->catalogs.for_write(next.catalogs);
    auto shared   = std::make_shared<const tile_image>(std::move(next));
    uint64 bytes  = 0;
    if (state_->disk) {
        const auto encoded = write_tile_image(*shared);
        bytes              = encoded.size();
        if (!fs::write_bytes(state_->tile_path(tile), encoded, fs::write_mode::replace)) {
            const std::scoped_lock lock{state_->mutex};
            ++state_->stats.failed_writes;
            return std::unexpected(store_error::io);
        }
    } else {
        bytes = shared->stored_bytes();
    }
    const std::scoped_lock lock{state_->mutex};
    ++state_->stats.tiles_written;
    state_->stats.bytes_written += bytes;
    state_->stats.largest_tile = std::max(state_->stats.largest_tile, bytes);
    state_->remember(tile, shared);
    return shared;
}

auto world_store::hold_writes(
    tile_coord tile
) -> void {
    const std::scoped_lock lock{state_->mutex};
    ++state_->write_holds[tile].count;
}

auto world_store::release_writes(
    tile_coord tile
) -> void {
    std::vector<std::function<void()>> waiting;
    {
        const std::scoped_lock lock{state_->mutex};
        const auto found = state_->write_holds.find(tile);
        if (found == state_->write_holds.end()) {
            return;
        }
        if (--found->second.count > 0) {
            return;
        }
        waiting = std::move(found->second.waiting);
        state_->write_holds.erase(found);
    }
    for (const auto& resume : waiting) {
        resume();
    }
}

auto world_store::defer_while_held(
    tile_coord tile, std::function<void()> resume
) -> bool {
    const std::scoped_lock lock{state_->mutex};
    const auto found = state_->write_holds.find(tile);
    if (found == state_->write_holds.end()) {
        return false;
    }
    found->second.waiting.push_back(std::move(resume));
    return true;
}

auto world_store::is_held(
    tile_coord tile
) const -> bool {
    const std::scoped_lock lock{state_->mutex};
    return state_->write_holds.contains(tile);
}

auto world_store::set_cache_tiles(
    std::size_t tiles
) -> void {
    const std::scoped_lock lock{state_->mutex};
    state_->cache_tiles = std::max<std::size_t>(tiles, 1);
    state_->trim(std::nullopt);
}

auto world_store::stats() const -> world_store_stats {
    const std::scoped_lock lock{state_->mutex};
    auto copy   = state_->stats;
    copy.cached = state_->cache.size();
    for (const auto& [tile, held] : state_->cache) {
        copy.cached_bytes += held.image ? held.image->stored_bytes() : 0;
    }
    return copy;
}

}  // namespace vw::content
