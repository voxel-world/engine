export module vw.world.content:generation.plan;

import std;

import vw.core;
import :storage.format;

export namespace vw::content {

struct plan_box {
    vec3i low{};
    vec3i high{};

    [[nodiscard]] constexpr auto meets(
        vec3i other_low, vec3i other_high
    ) const -> bool {
        return low.x <= other_high.x && high.x >= other_low.x && low.y <= other_high.y &&
            high.y >= other_low.y && low.z <= other_high.z && high.z >= other_low.z;
    }

    auto operator==(const plan_box&) const -> bool = default;
};

struct placed_object {
    std::string kind{};
    uint64 seed = 0;
    plan_box bounds{};
    uint8 rotation = 0;
    std::vector<int32> numbers{};

    auto operator==(const placed_object&) const -> bool = default;
};

struct ground_patch {
    vec2i low{};
    vec2i high{};
    std::optional<int32> level{};
    int32 blend = 0;

    [[nodiscard]] auto distance_to(int32 x, int32 z) const -> float32;

    auto operator==(const ground_patch&) const -> bool = default;
};

// см. docs/architecture/world.md#генерация-мира
struct region_plan {
    static constexpr int32 largest_object = 512;

    region_id region = void_region;
    std::vector<placed_object> objects{};
    std::vector<ground_patch> ground{};

    auto operator==(const region_plan&) const -> bool = default;
};

[[nodiscard]] auto encode_region_plan(const region_plan& plan) -> std::vector<uint8>;
[[nodiscard]] auto decode_region_plan(std::span<const uint8> bytes)
    -> std::expected<region_plan, store_error>;

}  // namespace vw::content
