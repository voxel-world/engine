export module vw.core:spatial.cube;

import std;

import :types;
import :vector;

export namespace vw::spatial::cube {

enum class axis : uint8 { x, y, z };

enum class face : uint8 {
    pos_x,
    neg_x,
    pos_y,
    neg_y,
    pos_z,
    neg_z,
};

inline constexpr int32 face_count = 6;

inline constexpr std::array faces{
    face::pos_x,
    face::neg_x,
    face::pos_y,
    face::neg_y,
    face::pos_z,
    face::neg_z,
};

[[nodiscard]] constexpr auto normal_axis(
    face value
) -> axis {
    return static_cast<axis>(std::to_underlying(value) / 2);
}

[[nodiscard]] constexpr auto axis_index(
    axis value
) -> int32 {
    return static_cast<int32>(value);
}

[[nodiscard]] constexpr auto is_positive(
    face value
) -> bool {
    return std::to_underlying(value) % 2 == 0;
}

[[nodiscard]] constexpr auto opposite(
    face value
) -> face {
    return static_cast<face>(std::to_underlying(value) ^ 1U);
}

[[nodiscard]] constexpr auto normal_offset(
    face value
) -> vec3i {
    const int32 step = is_positive(value) ? 1 : -1;
    switch (normal_axis(value)) {
        case axis::x:
            return {step, 0, 0};
        case axis::y:
            return {0, step, 0};
        default:
            return {0, 0, step};
    }
}

[[nodiscard]] constexpr auto boundary_coordinate(
    face value, int32 extent
) -> int32 {
    return is_positive(value) ? extent - 1 : 0;
}

[[nodiscard]] constexpr auto project_onto_face_plane(
    face value, vec3i point
) -> vec2i {
    switch (normal_axis(value)) {
        case axis::x:
            return {point.y, point.z};
        case axis::y:
            return {point.x, point.z};
        default:
            return {point.x, point.y};
    }
}

[[nodiscard]] constexpr auto lift_off_face_plane(
    face value, vec2i on_plane, int32 depth
) -> vec3i {
    switch (normal_axis(value)) {
        case axis::x:
            return {depth, on_plane.x, on_plane.y};
        case axis::y:
            return {on_plane.x, depth, on_plane.y};
        default:
            return {on_plane.x, on_plane.y, depth};
    }
}

[[nodiscard]] constexpr auto face_mask(
    face value
) -> uint8 {
    return static_cast<uint8>(1U << std::to_underlying(value));
}

inline constexpr auto all_faces_mask = static_cast<uint8>((1U << face_count) - 1U);

template <typename T>
struct per_face {
    using iterator       = typename std::array<T, face_count>::iterator;
    using const_iterator = typename std::array<T, face_count>::const_iterator;

    std::array<T, face_count> values{};

    [[nodiscard]] constexpr auto operator[](
        face value
    ) -> T& {
        return values[std::to_underlying(value)];
    }

    [[nodiscard]] constexpr auto operator[](
        face value
    ) const -> const T& {
        return values[std::to_underlying(value)];
    }

    [[nodiscard]] constexpr auto begin() -> iterator {
        return values.begin();
    }

    [[nodiscard]] constexpr auto end() -> iterator {
        return values.end();
    }

    [[nodiscard]] constexpr auto begin() const -> const_iterator {
        return values.begin();
    }

    [[nodiscard]] constexpr auto end() const -> const_iterator {
        return values.end();
    }

    auto operator==(const per_face&) const -> bool = default;
};

inline constexpr int32 edge_count     = 12;
inline constexpr int32 corner_count   = 8;
inline constexpr int32 neighbor_count = face_count + edge_count + corner_count;

inline constexpr auto face_offsets = [] {
    std::array<vec3i, face_count> offsets{};
    for (std::size_t at = 0; at < faces.size(); ++at) {
        offsets[at] = normal_offset(faces[at]);
    }
    return offsets;
}();

inline constexpr auto neighbor_offsets = [] {
    std::array<vec3i, neighbor_count> offsets{};
    std::size_t at = 0;
    for (int32 x = -1; x <= 1; ++x) {
        for (int32 y = -1; y <= 1; ++y) {
            for (int32 z = -1; z <= 1; ++z) {
                if (x != 0 || y != 0 || z != 0) {
                    offsets[at++] = vec3i{x, y, z};
                }
            }
        }
    }
    return offsets;
}();

inline constexpr auto edge_offsets = [] {
    std::array<vec3i, edge_count> offsets{};
    std::size_t at = 0;
    for (const vec3i offset : neighbor_offsets) {
        if (static_cast<int32>(offset.x != 0) + static_cast<int32>(offset.y != 0) +
                static_cast<int32>(offset.z != 0) ==
            2) {
            offsets[at++] = offset;
        }
    }
    return offsets;
}();

inline constexpr auto corner_offsets = [] {
    std::array<vec3i, corner_count> offsets{};
    std::size_t at = 0;
    for (const vec3i offset : neighbor_offsets) {
        if (offset.x != 0 && offset.y != 0 && offset.z != 0) {
            offsets[at++] = offset;
        }
    }
    return offsets;
}();

}  // namespace vw::spatial::cube
