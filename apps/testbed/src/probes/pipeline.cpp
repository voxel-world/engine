module vw.testbed;

import std;
import vw.core;
import vw.gfx;

namespace vw::testbed {

auto pipeline_probe::collect(
    const gfx::renderer& renderer, bool measuring
) -> void {
    if (!wanted_ || !measuring) {
        return;
    }

    const gfx::frame_probe_stats& frame = renderer.get_frame_probe_stats();

    const vec2<uint32> extent = renderer.get_render_extent();
    screen_pixels             = uint64{extent.x} * uint64{extent.y};
    msaa_samples              = renderer.get_msaa_samples();

    if (frame.pipeline_counted) {
        ++pipeline_frames;
        vertex_runs   += frame.vertex_invocations;
        fragment_runs += frame.fragment_invocations;
        primitives    += frame.clipped_primitives;
    }
    if (frame.cull_counted) {
        ++cull_frames;
        commands_offered += frame.commands_offered;
        commands_drawn   += frame.commands_drawn;
        commands_hidden  += frame.commands_hidden;
        draw_calls       += renderer.get_stats().draw_call_count;
        draws_filled     += frame.draws_filled;
        grass_calls      += renderer.get_grass_stats().draws != 0 ? 1U : 0U;
    }
    if (frame.hidden_counted) {
        ++hidden_frames;
        hidden_samples      += frame.hidden_samples_shown;
        hidden_samples_peak  = std::max(hidden_samples_peak, frame.hidden_samples_shown);
        hidden_frames_wrong += frame.hidden_samples_shown > 0 ? 1 : 0;
    }
}

auto pipeline_probe::collect_report(
    gfx::report& out
) const -> void {
    if (!wanted_) {
        return;
    }

    auto& section = out.section("pipeline");

    section.value("pipeline_frames", pipeline_frames).value("cull_frames", cull_frames);

    if (pipeline_frames > 0) {
        const auto frames   = static_cast<float64>(pipeline_frames);
        const auto fragment = static_cast<float64>(fragment_runs) / frames;

        section.value("vertex_runs_per_frame", static_cast<float64>(vertex_runs) / frames, 0)
            .value("primitives_per_frame", static_cast<float64>(primitives) / frames, 0)
            .value("fragment_runs_per_frame", fragment, 0)
            .value("screen_pixels", screen_pixels)
            .value("msaa_samples", static_cast<uint64>(msaa_samples))
            .value(
                "fragment_runs_per_pixel",
                screen_pixels > 0 ? fragment / static_cast<float64>(screen_pixels) : 0.0, 3
            );
    }

    if (cull_frames > 0) {
        const auto frames  = static_cast<float64>(cull_frames);
        const auto offered = static_cast<float64>(commands_offered) / frames;
        const auto drawn   = static_cast<float64>(commands_drawn) / frames;

        section.value("commands_offered_per_frame", offered, 0)
            .value("commands_drawn_per_frame", drawn, 0)
            .value("commands_drawn_percent", offered > 0.0 ? 100.0 * drawn / offered : 0.0, 1)
            .value("draw_calls_per_frame", static_cast<float64>(draw_calls) / frames, 1)
            .value("world_calls_drawing_per_frame", static_cast<float64>(draws_filled) / frames, 1)
            .value("grass_calls_per_frame", static_cast<float64>(grass_calls) / frames, 1);
    }

    // см. docs/architecture/render-geometry.md#геометрия-и-мешинг
    if (hidden_frames > 0) {
        const auto frames = static_cast<float64>(hidden_frames);

        section.value("hidden_frames", hidden_frames)
            .value(
                "commands_hidden_per_frame",
                cull_frames > 0 ? static_cast<float64>(commands_hidden) /
                                      static_cast<float64>(cull_frames)
                                : 0.0,
                0
            )
            .value("hidden_samples_shown_per_frame", static_cast<float64>(hidden_samples) / frames, 2)
            .value("hidden_samples_shown_peak", hidden_samples_peak)
            .value("hidden_frames_with_samples", hidden_frames_wrong);
    }
}

}  // namespace vw::testbed
