uint clusterOf(vec2 pixel, float depth) {
    float raw   = (log(max(depth, 1e-6)) * ubo.clusters.z_scale) + ubo.clusters.z_bias;
    uint slices = uint(ubo.clusters.slices);
    uint slice  = uint(clamp(int(floor(raw)), 0, int(slices) - 1));

    uint tile_x = min(uint(pixel.x / ubo.clusters.tile_size), ubo.clusters.tiles_x - 1u);
    uint tile_y = min(uint(pixel.y / ubo.clusters.tile_size), ubo.clusters.tiles_y - 1u);

    return (((slice * ubo.clusters.tiles_y) + tile_y) * ubo.clusters.tiles_x) + tile_x;
}
