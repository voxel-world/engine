export module vw.testbed:cameras;

import std;

import vw.core;
import :camera;

export namespace vw::testbed {

inline constexpr float32 path_clearance = 400.0f;

class parked_rig final : public camera_rig {
public:
    using camera_rig::camera_rig;

    [[nodiscard]] auto name() const -> std::string_view override {
        return "parked";
    }

    auto drive(const camera_hint& hint, float32 delta_time) -> void override;
};

class spin_rig final : public camera_rig {
public:
    using camera_rig::camera_rig;

    [[nodiscard]] auto name() const -> std::string_view override {
        return "spin";
    }

    auto drive(const camera_hint& hint, float32 delta_time) -> void override;

private:
    uint64 frame_ = 0;
};

class walk_rig final : public camera_rig {
public:
    using camera_rig::camera_rig;

    [[nodiscard]] auto name() const -> std::string_view override {
        return "walk";
    }

    auto drive(const camera_hint& hint, float32 delta_time) -> void override;

private:
    static constexpr float32 per_frame = 13.0f;

    uint64 frame_ = 0;
};

// см. docs/architecture/world.md#мировая-сетка
class fly_rig final : public camera_rig {
public:
    using camera_rig::camera_rig;

    [[nodiscard]] auto name() const -> std::string_view override {
        return "fly";
    }

    auto drive(const camera_hint& hint, float32 delta_time) -> void override;

private:
    static constexpr float32 clearance         = 1200.0f;
    static constexpr int32 columns_ahead       = 4;
    static constexpr float32 climbs_per_second = 4.0f;

    [[nodiscard]] auto ground_ahead_(vec2f at, vec2f heading) const -> std::optional<float32>;

    std::optional<std::chrono::steady_clock::time_point> last_;
    std::optional<float32> height_;
    float64 travelled_ = 0.0;
};

class ring_rig final : public camera_rig {
public:
    using camera_rig::camera_rig;

    [[nodiscard]] auto name() const -> std::string_view override {
        return "ring";
    }

    auto drive(const camera_hint& hint, float32 delta_time) -> void override;

private:
    static constexpr float32 lift_voxels = 40.0f;
    static constexpr float32 pitch       = -12.0f;

    uint64 frame_ = 0;
};

class orbit_rig final : public camera_rig {
public:
    using camera_rig::camera_rig;

    [[nodiscard]] auto name() const -> std::string_view override {
        return "orbit";
    }

    auto drive(const camera_hint& hint, float32 delta_time) -> void override;

private:
    static constexpr float32 radius = 1500.0f;

    uint64 frame_ = 0;
};

class cave_rig final : public camera_rig {
public:
    using camera_rig::camera_rig;

    [[nodiscard]] auto name() const -> std::string_view override {
        return "cave";
    }

    auto drive(const camera_hint& hint, float32 delta_time) -> void override;

private:
    static constexpr int32 probe_step   = 2;
    static constexpr int32 probe_bottom = -448;
    static constexpr int32 clearance    = 3;
    static constexpr int32 min_depth    = 12;
    static constexpr int32 wall_reach   = 64;
    static constexpr int32 column_step  = 8;
    static constexpr int32 search_rings = 24;

    [[nodiscard]] auto find_pocket_() const -> std::optional<vec3f>;

    std::optional<vec3f> pocket_;
    bool warned_  = false;
    uint64 frame_ = 0;
};

class rise_rig final : public camera_rig {
public:
    using camera_rig::camera_rig;

    [[nodiscard]] auto name() const -> std::string_view override {
        return "rise";
    }

    auto drive(const camera_hint& hint, float32 delta_time) -> void override;

private:
    float32 seconds_ = 0.0f;
};

class nod_rig final : public camera_rig {
public:
    using camera_rig::camera_rig;

    [[nodiscard]] auto name() const -> std::string_view override {
        return "nod";
    }

    auto drive(const camera_hint& hint, float32 delta_time) -> void override;

private:
    static constexpr float32 swing_degrees      = 80.0f;
    static constexpr float32 degrees_per_second = 60.0f;

    float32 seconds_ = 0.0f;
};

class sway_rig final : public camera_rig {
public:
    using camera_rig::camera_rig;

    [[nodiscard]] auto name() const -> std::string_view override {
        return "sway";
    }

    auto drive(const camera_hint& hint, float32 delta_time) -> void override;

private:
    static constexpr float32 span_voxels      = 6.0f;
    static constexpr float32 voxels_per_frame = 0.1f;
    static constexpr float32 back_voxels      = 8.0f;

    uint64 frame_ = 0;
};

class free_rig final : public camera_rig {
public:
    using camera_rig::camera_rig;

    [[nodiscard]] auto name() const -> std::string_view override {
        return "free";
    }

    [[nodiscard]] auto needs_ground() const -> bool override {
        return false;
    }

    auto drive(const camera_hint& hint, float32 delta_time) -> void override;

private:
    bool initialized_ = false;
};

[[nodiscard]] auto find_camera(std::string_view name) -> std::optional<camera_factory>;

[[nodiscard]] auto camera_names() -> std::vector<std::string_view>;

}  // namespace vw::testbed
