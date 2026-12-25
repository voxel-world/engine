export module vw.world:light.relight;

import std;

import vw.core;
import vw.world.content;
import :light.sky;

export namespace vw::ecs {

struct light_settings {
    uint32 voxels_per_tick = 16384;
};

struct relight_place {
    ::vw::content::model_view voxels{};
    ::vw::content::light_field* field = nullptr;
    ::vw::content::top_map_ptr tops{};
    bool solid = false;
};

// см. docs/architecture/world.md#свет-мира
class light_relight {
public:
    using finder = std::function<std::optional<relight_place>(vec3i)>;

    auto note_span(vec3i low, vec3i high) -> void;
    auto run(const finder& find, const light_settings& settings) -> uint32;
    auto clear() -> void;

    [[nodiscard]] auto backlog() const -> uint32 {
        return static_cast<uint32>(scans_.size() + dimming_.size() + brightening_.size());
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

    [[nodiscard]] auto place_of_(const finder& find, vec3i voxel) -> relight_place*;
    auto check_(const finder& find, vec3i voxel) -> void;
    auto dim_(const finder& find, uint32& consumed, uint32 budget) -> void;
    auto brighten_(const finder& find, uint32& consumed, uint32 budget) -> void;

    std::deque<scan> scans_;
    std::deque<dimming> dimming_;
    std::deque<vec3i> brightening_;
    std::unordered_map<vec3i, std::optional<relight_place>> places_;
    vec3i last_chunk_{};
    relight_place* last_ = nullptr;
};

}  // namespace vw::ecs
