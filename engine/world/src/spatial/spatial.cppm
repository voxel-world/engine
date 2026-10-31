export module vw.world:spatial;

import std;

import vw.core;
import :spatial.collision_catalog;

export namespace vw::ecs {

// см. docs/architecture/game-combat.md#игра-и-бой
using layer_mask = uint32;

namespace spatial_layer {

inline constexpr layer_mask none      = 0;
inline constexpr layer_mask terrain   = 1U << 0U;
inline constexpr layer_mask fixture   = 1U << 1U;
inline constexpr layer_mask character = 1U << 2U;
inline constexpr layer_mask prop      = 1U << 3U;
inline constexpr layer_mask solid     = 1U << 4U;
inline constexpr layer_mask all       = 0xFFFFFFFFU;

}  // namespace spatial_layer

inline constexpr std::array<std::string_view, 5> builtin_layers{"terrain", "fixture", "character", "prop", "solid"};
inline constexpr uint32 most_layers = 32;

class layer_table final {
public:
    layer_table();

    [[nodiscard]] static auto parse(std::string_view text) -> std::expected<layer_table, std::string>;
    [[nodiscard]] static auto load(const std::filesystem::path& file) -> std::expected<layer_table, std::string>;

    auto ensure(std::string_view name) -> layer_mask;
    [[nodiscard]] auto bit(std::string_view name) const -> layer_mask;
    [[nodiscard]] auto mask_of(std::string_view words) const -> layer_mask;
    [[nodiscard]] auto words_of(layer_mask mask) const -> std::string;

    [[nodiscard]] auto names() const -> std::span<const std::string> {
        return names_;
    }

private:
    std::vector<std::string> names_;
};

[[nodiscard]] auto remap_legacy_layers(
    layer_mask mask, const layer_table& source, const collision_catalog& target
) -> std::expected<uint32, std::string>;

// см. docs/architecture/game-controls.md#ввод-движение-и-камера
struct camera_pose final {
    vec3f position{0.0f, 0.0f, 0.0f};
    float32 pitch_degrees = 0.0f;
    float32 yaw_degrees   = 0.0f;
};

}  // namespace vw::ecs
