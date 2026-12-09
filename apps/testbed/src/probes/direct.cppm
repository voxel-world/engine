export module vw.testbed:probes.direct;

import std;

import vw.core;
import vw.gfx;

export namespace vw::testbed {

class direct_probe {
public:
    struct probe_sum {
        float64 reference = 0.0;
        float64 traced    = 0.0;
        uint32 frames     = 0;
    };

    explicit direct_probe(
        uint32 verify_every
    )
        : verify_every_{verify_every} {}

    auto collect(gfx::renderer& renderer, bool measuring) -> void;

    auto collect_report(gfx::report& out) const -> void;

private:
    auto account_(const gfx::direct_verify_readback& frame) -> void;

    uint32 verify_every_ = 0;
    uint64 frames_       = 0;
    uint64 checks_       = 0;
    uint64 restarts_     = 0;
    vec2<uint32> grid_{};
    std::vector<probe_sum> sums_;
};

}  // namespace vw::testbed
