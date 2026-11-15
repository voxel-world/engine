export module vw.world:spatial.collision_catalog;

import std;
import vw.core;
import vw.world.content;
import :physics;

export namespace vw::ecs {

struct collision_profile final {
    std::string name;
    physics::collision_filter filter;
};

struct collision_overrides final {
    std::optional<std::string> category;
    std::optional<std::vector<std::string>> block_mask;
    std::optional<std::vector<std::string>> overlap_mask;
    std::optional<physics::collision_mode> mode;
    std::optional<bool> overlap_events;
    std::optional<bool> contact_events;
};

enum class collision_target : uint8 { collider, field, query };

class collision_catalog final {
public:
    [[nodiscard]] static auto parse(std::string_view text)
        -> std::expected<collision_catalog, std::string>;
    [[nodiscard]] static auto load(const std::filesystem::path& file)
        -> std::expected<collision_catalog, std::string>;
    [[nodiscard]] static auto minimal() -> collision_catalog;

    [[nodiscard]] auto names() const -> std::span<const std::string> {
        return names_;
    }

    [[nodiscard]] auto profiles() const -> std::span<const collision_profile> {
        return profiles_;
    }

    [[nodiscard]] auto bit(std::string_view name) const -> uint32;
    [[nodiscard]] auto profile(std::string_view name) const -> const collision_profile*;
    [[nodiscard]] auto compile_mask(std::span<const std::string> names) const
        -> std::expected<uint32, std::string>;
    [[nodiscard]] auto remap_mask(uint32 mask, const collision_catalog& source) const
        -> std::expected<uint32, std::string>;
    [[nodiscard]] auto resolve(
        std::string_view name,
        const collision_overrides& overrides = {},
        collision_target target              = collision_target::collider
    ) const -> std::expected<physics::collision_filter, std::string>;

private:
    collision_catalog(std::vector<std::string> names, std::vector<collision_profile> profiles);

    std::vector<std::string> names_;
    std::vector<collision_profile> profiles_;
};

}  // namespace vw::ecs
