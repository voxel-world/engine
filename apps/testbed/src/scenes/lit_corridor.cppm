export module vw.testbed:scenes.lit_corridor;

import std;

import vw.core;
import vw.gfx;
import :app;
import :args;
import :camera;
import :scene;

export namespace vw::testbed {

class lit_corridor_scene final : public scene {
public:
    lit_corridor_scene(testbed_app& stand, const arg_reader& args);

    [[nodiscard]] auto name() const -> std::string_view override {
        return "lit-corridor";
    }

    [[nodiscard]] auto default_camera() const -> camera_hint override;
    [[nodiscard]] auto is_ready() const -> bool override;

    auto on_world_ready() -> void override;
    auto collect_report(gfx::report& out) const -> void override;
    auto ui() -> void override;

    static constexpr int32 hall_length       = 48;
    static constexpr int32 hall_half_width   = 2;
    static constexpr int32 turn_length       = 42;
    static constexpr int32 height_voxels     = 8;
    static constexpr int32 rock_above_voxels = 16;
    static constexpr int32 eye_height_voxels = 4;
    static constexpr int32 torch_along_turn  = 22;
    static constexpr int32 torch_height      = 5;
    static constexpr int32 lava_room_low     = 12;
    static constexpr int32 lava_room_side    = 12;
    static constexpr int32 lava_width        = 3;
    static constexpr int32 rune_from         = 28;
    static constexpr int32 rune_side         = 5;

private:
    auto build_() -> bool;

    std::string view_;
    std::optional<camera_hint> framing_;

    bool built_        = false;
    bool failed_       = false;
    int32 floor_voxel_ = 0;
    uint64 voxels_     = 0;
    uint64 emitters_   = 0;
    uint64 rune_       = 0;
};

}  // namespace vw::testbed
