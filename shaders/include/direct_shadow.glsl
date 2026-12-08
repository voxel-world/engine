const float DIRECT_SHADOW_SHORTEN = 0.05;

bool directShadowed(RaySurface surface, vec3 target) {
    vec3 base    = vec3(ubo.occupancy_base.xyz * 64);
    VoxelRay ray = voxelRayFrom(surface.voxels, surface.normal, surface.viewDepth * ubo.light_grid.w,
                                surface.rayFlags);
    vec3 toward  = (target - base) - ray.origin;
    float apart  = length(toward);
    if (apart <= DIRECT_SHADOW_SHORTEN) {
        return false;
    }
    VoxelHit hit = traceVoxelRay(ray, toward / apart, apart - DIRECT_SHADOW_SHORTEN);
    return hit.blocked;
}
