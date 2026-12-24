export module vw.world:light.bake;

import std;

import vw.core;
import vw.world.content;
import :light.column;
import :grid;

export namespace vw::ecs {

struct sky_bake_scratch {
    std::array<std::vector<::vw::content::voxel_occupancy>, 9> held{};
    std::array<std::vector<const ::vw::content::voxel_occupancy*>, 9> pointers{};
    light_column_scratch flood{};
};

[[nodiscard]] auto bake_sky_stacks(
    const std::array<std::vector<::vw::content::model_view>, 9>& stacks, sky_bake_scratch& space
) -> std::vector<::vw::content::light_field>;

struct light_settings {
    uint32 voxels_per_tick = 65536;
};

class sky_backlog {
public:
    auto note(vec3i chunk) -> void;
    auto erase(vec3i chunk) -> void;
    auto clear() -> void;

    [[nodiscard]] auto size() const -> uint32 {
        return static_cast<uint32>(chunks_.size());
    }

    template <typename Ready>
    [[nodiscard]] auto take(
        Ready&& ready
    ) -> std::vector<vec3i> {
        std::vector<vec3i> taken;
        std::erase_if(chunks_, [&](vec3i chunk) {
            if (!ready(chunk)) {
                return false;
            }
            taken.push_back(chunk);
            return true;
        });
        return taken;
    }

private:
    static constexpr std::size_t kept_chunks = 4096;

    std::unordered_set<vec3i> chunks_;
};

// см. docs/architecture/world.md#резидентность
class light_relight {
public:
    using materializer = std::function<bool(vec3i)>;

    auto note_cell(vec3i voxel) -> void;
    auto note_box(vec3i low, vec3i high) -> void;
    auto run(world_grid& grid, const light_settings& settings) -> uint32;
    auto clear() -> void;
    auto set_materializer(materializer may_create) -> void;

    [[nodiscard]] auto backlog() const -> uint32;

    [[nodiscard]] auto waiting() -> sky_backlog& {
        return waiting_;
    }

    [[nodiscard]] auto waiting() const -> const sky_backlog& {
        return waiting_;
    }

private:
    struct dimming {
        vec3i at{};
        uint8 level = 0;
    };

    struct scan {
        vec3i low{};
        vec3i high{};
        vec3i cursor{};
    };

    struct place {
        vec3i chunk{std::numeric_limits<int32>::min()};
        ::vw::content::model_view voxels;
        ::vw::content::light_field* field = nullptr;
        voxel stone{};
        bool loaded                       = false;
        bool open_air                     = false;
        uint8 open_level                  = 0;
    };

    [[nodiscard]] auto place_of_(world_grid& grid, vec3i voxel) -> const place&;
    [[nodiscard]] auto level_(world_grid& grid, vec3i voxel) -> std::optional<uint8>;
    [[nodiscard]] auto voxel_(world_grid& grid, vec3i at) -> voxel;
    auto put_(world_grid& grid, vec3i voxel, uint8 level) -> bool;
    auto check_(world_grid& grid, vec3i voxel) -> void;
    auto dim_(world_grid& grid, uint32& consumed, uint32 budget) -> void;
    auto brighten_(world_grid& grid, uint32& consumed, uint32 budget) -> void;
    auto settle_touched_() -> void;

    std::deque<scan> scans_;
    std::deque<dimming> dimming_;
    std::deque<vec3i> brightening_;
    std::vector<::vw::content::light_field*> touched_;
    place cached_;
    materializer may_create_;
    sky_backlog waiting_;
};

auto sky_seam_check(world_grid& grid, vec3i chunk, light_relight& relight) -> bool;

}  // namespace vw::ecs
