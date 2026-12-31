export module vw.atlas;

import std;
import vw.core;
import vw.game.worldgen;
import vw.world;
import vw.world.content;
import vw.gfx.image;
import vw.game.world_options;

export namespace vw::atlas {

inline constexpr int32 world_side   = content::tile_side_voxels * content::world_tiles_side;
inline constexpr int32 limit_pixels = 4096;
enum class map_layer : uint8 { regions, biomes, height, materials, vegetation };
inline constexpr std::array<std::string_view, 5> layer_names{
    "regions", "biomes", "height", "materials", "vegetation"
};

struct map_request {
    vec2i centre{};
    vec2i size{world_side, world_side};
    int32 scale     = 32;
    map_layer layer = map_layer::biomes;
    bool structures = false;
    bool caves      = false;
    bool grid       = false;
    bool start      = false;
    bool statistics = false;
    std::optional<int32> slice_y;
    [[nodiscard]] auto pixels() const -> vec2i;
    [[nodiscard]] auto corner() const -> vec2i;
    [[nodiscard]] auto point(vec2i pixel) const -> vec2i;
    [[nodiscard]] auto pixel_of(vec2i point) const -> vec2i;
    [[nodiscard]] auto valid() const -> bool;
    [[nodiscard]] auto needs_plans() const -> bool;
};

struct options {
    game::world_options world;
    map_request request;
    std::filesystem::path png;
    std::vector<vec2i> probes;
    bool fit        = true;
    bool auto_scale = true;
};

[[nodiscard]] auto parse_options(std::span<char*> arguments) -> std::expected<options, std::string>;
[[nodiscard]] auto overview_size(const game::terrain_params& terrain, game::world_settings settings)
    -> int32;
[[nodiscard]] auto fit_request(const options& args, const game::terrain_params& terrain)
    -> std::expected<map_request, std::string>;
[[nodiscard]] auto read_settings(const game::world_options& world)
    -> std::expected<game::terrain_params, std::string>;

struct map_sample {
    content::region_id region = content::void_region;
    int32 height              = 0;
    uint8 biome               = 0;
    voxel surface{};
    uint8 cover                                      = 0;
    auto operator==(const map_sample&) const -> bool = default;
};

struct map_statistics {
    std::map<std::string, uint32> counts;
    std::vector<uint32> biomes;
    uint32 land          = 0;
    uint32 overlaps      = 0;
    uint32 intersections = 0;
    uint32 rejected      = 0;
    float64 area_tiles   = 0;
};

struct map_snapshot {
    map_request request;
    std::shared_ptr<const game::relief_noise> relief;
    std::vector<map_sample> samples;
    std::vector<content::placed_object> objects;
    std::vector<vec2i> trees;
    map_statistics stats;

    [[nodiscard]] auto at(vec2i pixel) const -> const map_sample&;
};

auto measure_objects(std::span<const content::placed_object> objects, map_statistics& stats)
    -> void;
[[nodiscard]] auto sample_at(const game::relief_noise& relief, vec2i point, map_layer layer)
    -> map_sample;

class map_builder final {
public:
    map_builder(
        task_executor& executor,
        map_request request,
        game::terrain_params terrain,
        game::world_settings settings
    );
    ~map_builder();
    map_builder(const map_builder&)                    = delete;
    auto operator=(const map_builder&) -> map_builder& = delete;

    auto cancel() -> void;
    [[nodiscard]] auto ready() -> bool;
    [[nodiscard]] auto finish() -> std::expected<map_snapshot, std::string>;

private:
    struct tile_work {
        vec2i coord;
        std::vector<content::region_id> regions;
        std::vector<vec2i> trees;
    };
    enum class stage : uint8 { terrain, plans, trees, complete };
    auto submit_(std::size_t count) -> void;
    auto run_(std::size_t index) -> void;
    auto sample_tile_(tile_work& tile) -> void;
    auto trees_(tile_work& tile) -> void;

    map_snapshot map_;
    ecs::generation_levels levels_;
    game::flora flora_;
    std::vector<tile_work> tiles_;
    std::vector<content::region_plan> plans_;
    std::vector<uint32> rejected_;
    std::atomic<bool> cancelled_ = false;
    stage stage_                 = stage::terrain;
    task_group<std::size_t> jobs_;
};

[[nodiscard]] auto build_map(
    task_executor& executor,
    map_request request,
    game::terrain_params terrain,
    game::world_settings settings
) -> std::expected<map_snapshot, std::string>;
[[nodiscard]] auto render_map(const map_snapshot& map) -> gfx::image_rgba;
[[nodiscard]] auto structure_color(std::string_view kind) -> color;
[[nodiscard]] auto biome_color(std::string_view name) -> color;
[[nodiscard]] auto height_color(int32 height) -> color;
[[nodiscard]] auto save_map(const std::filesystem::path& path, const gfx::image_rgba& image)
    -> std::expected<void, std::string>;
}  // namespace vw::atlas
