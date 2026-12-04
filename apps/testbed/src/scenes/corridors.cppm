export module vw.testbed:scenes.corridors;

import std;

import vw.core;
import vw.gfx;
import :app;
import :args;
import :camera;
import :scene;

export namespace vw::testbed {

class corridors_scene final : public scene {
public:
    corridors_scene(testbed_app& stand, const arg_reader& args);

    [[nodiscard]] auto name() const -> std::string_view override {
        return "corridors";
    }

    [[nodiscard]] auto default_camera() const -> camera_hint override;
    [[nodiscard]] auto is_ready() const -> bool override;

    auto on_world_ready() -> void override;
    auto collect_report(gfx::report& out) const -> void override;
    auto ui() -> void override;

    static constexpr int32 rooms_per_side     = 8;
    static constexpr int32 room_voxels        = 24;
    static constexpr int32 span_voxels        = rooms_per_side * room_voxels;
    static constexpr int32 height_voxels      = 12;
    static constexpr int32 rock_above_voxels  = 16;
    static constexpr int32 thickest_wall      = 7;
    static constexpr int32 door_width_voxels  = 4;
    static constexpr int32 door_height_voxels = 8;
    static constexpr int32 eye_height_voxels  = 5;
    static constexpr int32 sight_room_row     = 3;
    static constexpr int32 sealed_door_stride = 2;
    static constexpr int32 fire_lamp_stride   = 4;

private:
    auto build_() -> bool;

    std::optional<camera_hint> framing_;

    bool built_        = false;
    bool failed_       = false;
    int32 floor_voxel_ = 0;
    uint64 voxels_     = 0;
    uint64 walls_      = 0;
    uint64 doors_      = 0;
    uint64 lamps_      = 0;
};

}  // namespace vw::testbed
