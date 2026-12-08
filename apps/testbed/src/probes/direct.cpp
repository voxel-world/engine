module vw.testbed;

import std;
import vw.core;
import vw.gfx;

namespace vw::testbed {
namespace {

constexpr float64 dark_level      = 0.002;
constexpr float64 lit_level       = 0.05;
constexpr float64 error_floor     = 0.05;
constexpr float64 still_tolerance = 0.01;

auto luma_of(
    vec4f colour
) -> float64 {
    return (0.2126 * colour.x) + (0.7152 * colour.y) + (0.0722 * colour.z);
}

auto quantile_of(
    std::vector<float64>& values, float64 share
) -> float64 {
    if (values.empty()) {
        return 0.0;
    }
    const auto at = static_cast<std::size_t>(share * static_cast<float64>(values.size() - 1));
    std::ranges::nth_element(values, values.begin() + static_cast<std::ptrdiff_t>(at));
    return values[at];
}

struct direct_summary {
    uint64 probes  = 0;
    uint64 lit     = 0;
    uint64 leaks   = 0;
    uint64 misses  = 0;
    float64 ratio  = 0.0;
    float64 median = 0.0;
    float64 upper  = 0.0;
    float64 frames = 0.0;
};

auto summarise(
    std::span<const direct_probe::probe_sum> sums
) -> direct_summary {
    direct_summary out;
    float64 reference = 0.0;
    float64 traced    = 0.0;
    uint64 checks     = 0;
    std::vector<float64> errors;

    for (const auto& probe : sums) {
        if (probe.frames == 0) {
            continue;
        }
        const auto count     = static_cast<float64>(probe.frames);
        const float64 wanted = probe.reference / count;
        const float64 got    = probe.traced / count;

        ++out.probes;
        checks += probe.frames;
        reference += wanted;
        traced += got;

        if (wanted < dark_level && got > lit_level) {
            ++out.leaks;
        }
        if (wanted > lit_level && got < dark_level) {
            ++out.misses;
        }
        if (wanted > lit_level) {
            ++out.lit;
            errors.push_back(std::abs(got - wanted) / std::max(wanted, error_floor));
        }
    }

    out.ratio  = reference > 0.0 ? traced / reference : 0.0;
    out.median = quantile_of(errors, 0.5);
    out.upper  = quantile_of(errors, 0.9);
    out.frames =
        out.probes > 0 ? static_cast<float64>(checks) / static_cast<float64>(out.probes) : 0.0;
    return out;
}

}  // namespace

auto direct_probe::collect(
    gfx::renderer& renderer, bool measuring
) -> void {
    if (verify_every_ == 0) {
        return;
    }

    if (auto frame = renderer.take_direct_verify()) {
        account_(*frame);
    }

    if (!measuring) {
        return;
    }
    ++frames_;
    if ((frames_ % verify_every_) == 0) {
        renderer.request_direct_verify();
    }
}

auto direct_probe::account_(
    const gfx::direct_verify_readback& frame
) -> void {
    if (frame.probes != grid_) {
        grid_ = frame.probes;
        sums_.assign(frame.items.size(), probe_sum{});
    }

    ++checks_;
    for (std::size_t index = 0; index < frame.items.size(); ++index) {
        const gfx::gpu_direct_probe& item = frame.items[index];
        probe_sum& sum                    = sums_[index];

        const bool inside    = item.reference.w >= 1.0F;
        const bool converged = item.traced.w >= static_cast<float32>(gfx::direct_history_frames);
        if (!inside || !converged) {
            sum = {};
            continue;
        }

        const float64 wanted = luma_of(item.reference);
        if (sum.frames > 0) {
            const float64 before = sum.reference / static_cast<float64>(sum.frames);
            if (std::abs(wanted - before) > (still_tolerance * before) + 1.0e-4) {
                sum = {};
                ++restarts_;
            }
        }

        sum.reference += wanted;
        sum.traced += luma_of(item.traced);
        ++sum.frames;
    }

    const direct_summary summary = summarise(std::span<const probe_sum>{sums_});
    log::info(
        "verify-direct: {} probes, {} lit, traced/reference {:.3f}, error median {:.3f} p90 "
        "{:.3f}, "
        "{} leaks, {} misses",
        summary.probes,
        summary.lit,
        summary.ratio,
        summary.median,
        summary.upper,
        summary.leaks,
        summary.misses
    );
}

auto direct_probe::collect_report(
    gfx::report& out
) const -> void {
    if (checks_ == 0) {
        return;
    }

    const direct_summary summary = summarise(std::span<const probe_sum>{sums_});

    out.section("direct (verify)")
        .value("checks", checks_)
        .value("probes", summary.probes)
        .value("lit_probes", summary.lit)
        .value("checks_per_probe", summary.frames, 1)
        .value("restarts", restarts_)
        .value("traced_over_reference", summary.ratio, 3)
        .value("error_median", summary.median, 3)
        .value("error_p90", summary.upper, 3)
        .value("leaks", summary.leaks)
        .value("misses", summary.misses);
}

}  // namespace vw::testbed
