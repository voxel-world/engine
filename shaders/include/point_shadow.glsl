const float POINT_SHADOW_SHORTEN = 0.05;

bool pointShadowed(RaySurface surface, vec3 target, uint skipModel) {
    vec3 base    = vec3(ubo.occupancy_base.xyz * 64);
    VoxelRay ray = voxelRayFrom(surface.voxels, surface.normal, surface.viewDepth * ubo.light_grid.w,
                                surface.rayFlags);
    vec3 toward  = (target - base) - ray.origin;
    float apart  = length(toward);
    if (apart <= POINT_SHADOW_SHORTEN) {
        return false;
    }
    modelRaySkip  = skipModel;
    bool blocked  = voxelRayBlocked(ray, toward / apart, apart - POINT_SHADOW_SHORTEN);
    modelRaySkip  = 0u;
    return blocked;
}
