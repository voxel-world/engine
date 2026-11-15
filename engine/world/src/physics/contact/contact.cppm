export module vw.world:physics.contact;

import std;

import vw.core;
import vw.world.content;
import :physics.geometry;
import :physics.voxels;

export namespace vw::physics {

inline constexpr std::size_t most_contact_points = 4;

struct contact_point final {
    vec3f position{0.0f, 0.0f, 0.0f};
    float32 depth = 0.0f;
    uint32 key    = 0;
};

struct contact_manifold final {
    vec3f normal{0.0f, 1.0f, 0.0f};
    std::array<contact_point, most_contact_points> points{};
    uint32 count = 0;
    uint32 key   = 0;

    [[nodiscard]] auto deepest() const -> float32 {
        float32 most = 0.0f;
        for (uint32 index = 0; index < count; ++index) {
            most = std::max(most, points[index].depth);
        }
        return most;
    }
};

[[nodiscard]] auto box_contact(const oriented_box& a, const oriented_box& b)
    -> std::optional<contact_manifold>;
[[nodiscard]] auto box_contact_facing(
    const oriented_box& a, const oriented_box& b, const vec3f& toward_a
) -> contact_manifold;

class voxel_contact_finder final {
public:
    [[nodiscard]] static auto region_for(const oriented_box& box, float32 cell_units) -> cell_box;

    auto find(
        const oriented_box& box,
        const voxel_block& block,
        float32 cell_units,
        std::vector<contact_manifold>& out,
        float32 inflated = 0.0f
    ) -> void;

private:
    struct face_group final {
        uint32 axis         = 0;
        int32 sign          = 1;
        int32 layer         = 0;
        float32 face        = 0.0f;
        float32 least_depth = 0.0f;
    };

    std::vector<face_group> groups_;
    std::vector<std::pair<uint32, vec3i>> touched_;
    std::vector<contact_point> gathered_;
};

}  // namespace vw::physics
