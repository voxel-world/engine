const float LOCAL_SAMPLE_NONE    = -1.0;
const float LOCAL_SAMPLE_SKIPPED = -2.0;

bool localSampledAt(ivec2 pixel, uint frame, uint every) {
    const uint ORDER[4] = uint[4](0u, 2u, 3u, 1u);
    uint slot = ORDER[uint(pixel.x & 1) + (uint(pixel.y & 1) * 2u)];
    return ((slot * every) >> 2u) == (frame % every);
}

ivec2 localBlockOf(uint every) {
    return ivec2(every >= 2u ? 2 : 1, every >= 4u ? 2 : 1);
}

ivec2 localTracedIn(ivec2 block, ivec2 size, uint frame, uint every) {
    for (int i = 0; i < size.x * size.y; ++i) {
        ivec2 offset = ivec2(i % size.x, i / size.x);
        if (localSampledAt((block * size) + offset, frame, every)) {
            return offset;
        }
    }
    return ivec2(0);
}
