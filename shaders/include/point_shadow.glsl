const float POINT_SHADOW_SHORTEN = 0.05;

uint pointRaysLit     = 0u;
uint pointRaysRock    = 0u;
uint pointRaysModel   = 0u;
uint pointRaySteps    = 0u;
uint pointRayLitSteps = 0u;

bool pointShadowed(RaySurface surface, vec3 target, uint skipModel) {
    vec3 base    = vec3(ubo.occupancy_base.xyz * 64);
    VoxelRay ray = voxelRayFrom(surface.voxels, surface.normal, surface.viewDepth * ubo.light_grid.w,
                                surface.rayFlags);
    vec3 toward  = (target - base) - ray.origin;
    float apart  = length(toward);
    float reach  = apart - POINT_SHADOW_SHORTEN;
    if (apart <= POINT_SHADOW_SHORTEN || reach <= ray.skip) {
        ++pointRaysLit;
        return false;
    }

    vec3 direction   = toward / apart;
    vec3 start       = ray.origin + (direction * ray.skip);
    float length     = reach - ray.skip;
    OccupancyHit hit = marchOccupancy(ubo.occupancy_base.xyz, start, direction, length, 0);
    uint steps       = uint(hit.steps);
    pointRaySteps   += steps;
    if (hit.found) {
        ++pointRaysRock;
        return true;
    }

    modelRaySkip = skipModel;
    bool blocked = traceModelRaysUntil(start, direction, length, true) >= 0.0;
    modelRaySkip = 0u;
    if (blocked) {
        ++pointRaysModel;
    } else {
        ++pointRaysLit;
        pointRayLitSteps += steps;
    }
    return blocked;
}
