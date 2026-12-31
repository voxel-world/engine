module vw.arena;

import std;

import vw.core;

namespace vw::arena {
namespace {

struct named_pose {
    std::string_view name;
    shot_pose pose;
};

constexpr shot_pose close_pose{
    .from_post_voxels    = {0.0F, 14.0F},
    .above_ground_voxels = 2.5F,
    .pitch_degrees       = -3.0F,
    .yaw_degrees         = 180.0F,
    .time_of_day         = 0.42F,
};

constexpr std::array<named_pose, 5> named_poses{{
    {"clearing",
     {.from_post_voxels    = {0.0F, 40.0F},
      .above_ground_voxels = 14.0F,
      .pitch_degrees       = -12.0F,
      .yaw_degrees         = 180.0F,
      .time_of_day         = 0.42F}},
    {"forest",
     {.from_post_voxels    = {20.0F, -170.0F},
      .above_ground_voxels = 10.0F,
      .pitch_degrees       = -5.0F,
      .yaw_degrees         = 180.0F,
      .time_of_day         = 0.42F}},
    {"night",
     {.from_post_voxels    = close_pose.from_post_voxels,
      .above_ground_voxels = close_pose.above_ground_voxels,
      .pitch_degrees       = close_pose.pitch_degrees,
      .yaw_degrees         = close_pose.yaw_degrees,
      .time_of_day         = 0.0F}},
    {"close", close_pose},
    {"entrance",
     {.from_post_voxels    = {0.0F, -10.0F},
      .above_ground_voxels = 4.0F,
      .pitch_degrees       = -4.0F,
      .yaw_degrees         = 0.0F,
      .time_of_day         = 0.42F}},
}};

constexpr std::array<std::string_view, named_poses.size()> pose_names{
    named_poses[0].name,
    named_poses[1].name,
    named_poses[2].name,
    named_poses[3].name,
    named_poses[4].name
};

auto read_numbers(
    std::string_view text
) -> std::optional<std::vector<float32>> {
    std::vector<float32> numbers;
    for (const auto part : text | std::views::split(',')) {
        const std::string_view piece{part.begin(), part.end()};
        float32 parsed  = 0.0F;
        const auto done = std::from_chars(piece.data(), piece.data() + piece.size(), parsed);
        if (done.ec != std::errc{} || done.ptr != piece.data() + piece.size()) {
            return std::nullopt;
        }
        numbers.push_back(parsed);
    }
    return numbers;
}

}  // namespace

auto shot_pose_names() -> std::span<const std::string_view> {
    return pose_names;
}

auto find_shot_pose(
    std::string_view wanted
) -> std::optional<shot_pose> {
    if (const auto found = std::ranges::find(named_poses, wanted, &named_pose::name);
        found != named_poses.end()) {
        return found->pose;
    }

    const auto numbers = read_numbers(wanted);
    if (!numbers || numbers->size() < 5 || numbers->size() > 6) {
        return std::nullopt;
    }
    const auto& n = *numbers;
    return shot_pose{
        .from_post_voxels    = {n[0], n[1]},
        .above_ground_voxels = n[2],
        .pitch_degrees       = n[3],
        .yaw_degrees         = n[4],
        .time_of_day         = n.size() == 6 ? n[5] : 0.5F,
    };
}

}  // namespace vw::arena
