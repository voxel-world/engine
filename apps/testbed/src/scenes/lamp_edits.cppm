export module vw.testbed:scenes.lamp_edits;

import std;

import vw.core;
import vw.gfx;
import :app;
import :args;
import :scene;

export namespace vw::testbed {

class lamp_edits_scene final : public scene {
public:
    lamp_edits_scene(testbed_app& stand, const arg_reader& args);

    [[nodiscard]] auto name() const -> std::string_view override {
        return "lamp-edits";
    }

    [[nodiscard]] auto default_camera() const -> camera_hint override;

    auto on_world_ready() -> void override;
    auto tick(float32 delta_time) -> void override;
    auto collect_report(gfx::report& out) const -> void override;
    auto ui() -> void override;

private:
    std::optional<camera_hint> framing_;

    static constexpr int32 side    = 16;
    static constexpr int32 spacing = 4;
    static constexpr int32 cells   = side * side;

    auto start_() -> void;

    int32 per_frame_ = 1;

    bool inert_ = false;

    int32 cursor_  = 0;
    uint64 placed_ = 0;
    bool started_  = false;

    uint64 mesh_base_  = 0;
    uint64 quads_base_ = 0;

    float64 quads_per_chunk_base_ = 0.0;
};

}  // namespace vw::testbed
