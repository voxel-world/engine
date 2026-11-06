module;

export module vw.core:build_info;

import std;

export namespace vw::build_info {

inline constexpr std::string_view version = VW_ENGINE_VERSION;
inline constexpr std::string_view build_type = VW_ENGINE_BUILD_TYPE;

[[nodiscard]] inline auto to_string() -> std::string {
    return std::format("vw_engine {}-{}", version, build_type);
}

}  // namespace vw::build_info
