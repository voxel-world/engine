module vw.world.content;

import std;
import vw.core;

namespace vw::content {

namespace {

constexpr int32 io_attempts = 3;
constexpr std::chrono::milliseconds io_pause{20};

auto retry_io(
    const auto& attempt
) -> std::invoke_result_t<decltype(attempt)> {
    auto done = attempt();
    for (int32 tried = 1; tried < io_attempts && !done && done.error() == store_error::io;
         ++tried) {
        std::this_thread::sleep_for(io_pause);
        done = attempt();
    }
    return done;
}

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

auto plan_file_name(
    region_id region
) -> std::string {
    return std::format("{}.plan", region);
}

struct world_store::state {
    struct open_tile {
        std::shared_mutex mutex;
        std::optional<tile_file> file;
    };

    struct held_tile {
        std::shared_ptr<open_tile> tile;
        uint64 used  = 0;
        uint64 bytes = 0;
    };

    struct held_writes {
        uint32 count = 0;
        std::vector<std::function<void()>> waiting;
    };

    world_manifest manifest;
    catalog_versions catalogs;
    std::filesystem::path root;
    bool disk               = false;
    std::size_t cache_tiles = world_store::default_cache_tiles;

    mutable std::mutex mutex;
    std::unordered_map<tile_coord, held_tile> tiles;
    std::unordered_map<tile_coord, held_writes> write_holds;
    std::unordered_map<region_id, region_plan> plans;
    uint64 clock = 0;
    world_store_stats stats;

    [[nodiscard]] auto tile_path(
        tile_coord tile
    ) const -> std::filesystem::path {
        return root / std::filesystem::path{world_tiles_folder} / tile_file_name(tile);
    }

    [[nodiscard]] auto plan_path(
        region_id region
    ) const -> std::filesystem::path {
        return root / std::filesystem::path{world_plans_folder} / plan_file_name(region);
    }

    auto trim() -> void {
        while (disk && tiles.size() > cache_tiles) {
            auto oldest = tiles.end();
            for (auto it = tiles.begin(); it != tiles.end(); ++it) {
                if (it->second.tile.use_count() == 1 &&
                    (oldest == tiles.end() || it->second.used < oldest->second.used)) {
                    oldest = it;
                }
            }
            if (oldest == tiles.end()) {
                return;
            }
            tiles.erase(oldest);
        }
    }

    [[nodiscard]] auto hold(
        tile_coord tile
    ) -> std::shared_ptr<open_tile> {
        const std::scoped_lock lock{mutex};
        auto& held = tiles[tile];
        if (!held.tile) {
            held.tile = std::make_shared<open_tile>();
        }
        held.used   = ++clock;
        auto shared = held.tile;
        trim();
        return shared;
    }

    auto note_bytes(
        tile_coord tile, const tile_file& file
    ) -> void {
        const uint64 bytes = disk ? sizeof(tile_index) : file.file_bytes();
        const std::scoped_lock lock{mutex};
        if (const auto found = tiles.find(tile); found != tiles.end()) {
            found->second.bytes = bytes;
        }
    }

    [[nodiscard]] auto open_file(
        tile_coord tile, open_tile& held, bool create
    ) -> std::expected<void, store_error> {
        if (held.file && (held.file->index() || !create)) {
            return {};
        }
        std::unique_ptr<tile_device> device;
        if (!disk) {
            if (held.file) {
                return {};
            }
            device = std::make_unique<memory_tile_device>();
        } else {
            const auto path   = tile_path(tile);
            const auto exists = fs::exists(path);
            if (!exists) {
                return std::unexpected(store_error::io);
            }
            if (!*exists && !create) {
                return {};
            }
            if (held.file) {
                return {};
            }
            auto file = fs::random_file::open(path);
            if (!file) {
                return std::unexpected(store_error::io);
            }
            device = std::make_unique<disk_tile_device>(std::move(*file));
        }
        auto opened = tile_file::open(std::move(device), tile);
        if (!opened) {
            return std::unexpected(opened.error());
        }
        if (opened->index()) {
            if (auto checked = catalogs.check(opened->index()->catalogs); !checked) {
                return std::unexpected(checked.error());
            }
            const std::scoped_lock lock{mutex};
            ++stats.tiles_read;
        }
        held.file.emplace(std::move(*opened));
        note_bytes(tile, *held.file);
        return {};
    }

    template <typename Read>
    [[nodiscard]] auto read(
        tile_coord tile, Read&& use
    ) -> std::expected<void, store_error> {
        const auto held = hold(tile);
        {
            const std::shared_lock lock{held->mutex};
            if (held->file) {
                return use(*held->file);
            }
        }
        const std::scoped_lock lock{held->mutex};
        if (auto opened = open_file(tile, *held, false); !opened) {
            return std::unexpected(opened.error());
        }
        return held->file ? use(*held->file) : std::expected<void, store_error>{};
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
    const auto plans = root / std::filesystem::path{world_plans_folder};
    for (const auto& folder : {root, tiles, plans}) {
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
    for (const std::string_view name : {world_tiles_folder, world_plans_folder}) {
        const auto folder = root / std::filesystem::path{name};
        if (const auto present = fs::exists(folder); present && !*present) {
            if (!fs::create_directory(folder)) {
                return std::unexpected(store_error::io);
            }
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

auto world_store::load_index(
    tile_coord tile
) -> std::expected<index_ptr, store_error> {
    index_ptr found;
    auto read = retry_io([&] {
        return state_->read(tile, [&](const tile_file& file) -> std::expected<void, store_error> {
            found = file.index();
            return {};
        });
    });
    if (!read) {
        return std::unexpected(read.error());
    }
    return found;
}

auto world_store::load_column(
    vec2i column
) -> std::expected<column_ptr, store_error> {
    const auto tile = tile_of_column(column);
    column_ptr found;
    const auto pick = [&](const tile_file& file) -> std::expected<void, store_error> {
        if (!file.index()) {
            return {};
        }
        auto data =
            file.read_column(column.x - (tile.x * tile_chunks), column.y - (tile.y * tile_chunks));
        if (!data) {
            return std::unexpected(data.error());
        }
        found = std::make_shared<const column_data>(std::move(*data));
        return {};
    };
    auto read = retry_io([&] { return state_->read(tile, pick); });
    if (!read) {
        return std::unexpected(read.error());
    }
    return found;
}

auto world_store::update_tile(
    tile_coord tile, const tile_change& change
) -> std::expected<index_ptr, store_error> {
    return retry_io([&] { return update_once_(tile, change); });
}

auto world_store::update_once_(
    tile_coord tile, const tile_change& change
) -> std::expected<index_ptr, store_error> {
    const auto held = state_->hold(tile);
    const std::scoped_lock tile_lock{held->mutex};
    if (auto opened = state_->open_file(tile, *held, true); !opened) {
        return std::unexpected(opened.error());
    }
    auto& file          = *held->file;
    const uint64 before = file.written_bytes();
    auto written        = file.commit(
        change,
        state_->catalogs.for_write(
            file.index() ? std::span<const catalog_entry>{file.index()->catalogs} :
                           std::span<const catalog_entry>{}
        )
    );
    if (!written) {
        if (state_->disk) {
            held->file.reset();
        }
        const std::scoped_lock lock{state_->mutex};
        ++state_->stats.failed_writes;
        return std::unexpected(written.error());
    }
    state_->note_bytes(tile, file);
    const std::scoped_lock lock{state_->mutex};
    ++state_->stats.tiles_written;
    state_->stats.bytes_written += file.written_bytes() - before;
    state_->stats.largest_tile = std::max(state_->stats.largest_tile, file.file_bytes());
    return *written;
}

auto world_store::load_plan(
    region_id region
) -> std::expected<std::optional<region_plan>, store_error> {
    if (!state_->disk) {
        const std::scoped_lock lock{state_->mutex};
        const auto found = state_->plans.find(region);
        return found != state_->plans.end() ? std::optional{found->second} : std::nullopt;
    }
    constexpr uint64 most_bytes = 64ULL * 1024ULL * 1024ULL;
    const auto path             = state_->plan_path(region);
    const auto present          = fs::exists(path);
    if (!present) {
        return std::unexpected(store_error::io);
    }
    if (!*present) {
        return std::nullopt;
    }
    const auto bytes = retry_io([&]() -> std::expected<std::vector<uint8>, store_error> {
        auto read = fs::read_bytes(path, most_bytes);
        if (!read) {
            return std::unexpected(store_error::io);
        }
        return std::move(*read);
    });
    if (!bytes) {
        return std::unexpected(bytes.error());
    }
    auto plan = decode_region_plan(*bytes);
    if (!plan) {
        return std::unexpected(plan.error());
    }
    if (plan->region != region) {
        return std::unexpected(store_error::malformed);
    }
    return std::move(*plan);
}

auto world_store::save_plan(
    const region_plan& plan
) -> std::expected<void, store_error> {
    if (!state_->disk) {
        const std::scoped_lock lock{state_->mutex};
        state_->plans.insert_or_assign(plan.region, plan);
        return {};
    }
    const auto bytes = encode_region_plan(plan);
    return retry_io([&]() -> std::expected<void, store_error> {
        if (!fs::write_bytes(state_->plan_path(plan.region), bytes, fs::write_mode::replace)) {
            return std::unexpected(store_error::io);
        }
        return {};
    });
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
    state_->trim();
}

auto world_store::stats() const -> world_store_stats {
    const std::scoped_lock lock{state_->mutex};
    auto copy   = state_->stats;
    copy.cached = state_->tiles.size();
    for (const auto& [tile, held] : state_->tiles) {
        copy.cached_bytes += held.bytes;
    }
    return copy;
}

}  // namespace vw::content
