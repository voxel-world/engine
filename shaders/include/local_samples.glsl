const float LOCAL_SAMPLE_NONE    = -1.0;
const float LOCAL_SAMPLE_SKIPPED = -2.0;

bool localSampledAt(ivec2 pixel, uint frame, uint every) {
    const uint ORDER[4] = uint[4](0u, 2u, 3u, 1u);
    uint slot = ORDER[uint(pixel.x & 1) + (uint(pixel.y & 1) * 2u)];
    return ((slot * every) >> 2u) == (frame % every);
}
