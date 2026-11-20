module;

export module vw.core;

import std;

export import :types;
export import :time.timing;
export import :time.latency;
export import :fs;
export import :log;
export import :json;
export import :vector;
export import :matrix;
export import :transform;
export import :color.color;
export import :color.palette;
export import :math;
export import :spatial;
export import :spatial.cube;
export import :voxel.colors;
export import :voxel.catalog;
export import :voxel.materials;
export import :model;
export import :animation;
export import :tasks.executor;

export namespace vw::build_info {

inline constexpr std::string_view version    = VW_ENGINE_VERSION;
inline constexpr std::string_view build_type = VW_ENGINE_BUILD_TYPE;

[[nodiscard]] inline auto to_string() -> std::string {
    return std::format("vw_engine {}-{}", version, build_type);
}

}  // namespace vw::build_info
