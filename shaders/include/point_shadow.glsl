const float POINT_SHADOW_SHORTEN    = 0.05;
const float POINT_SHADOW_SLANT_LIFT = 0.06;

uint pointRaysLit     = 0u;
uint pointRaysRock    = 0u;
uint pointRaysModel   = 0u;
uint pointRaySteps    = 0u;
uint pointRayLitSteps = 0u;

bool pointShadowed(RaySurface surface, vec3 target, uint light) {
    vec3 base    = vec3(ubo.occupancy_base.xyz * 64);
    VoxelRay ray = voxelRayFrom(surface.voxels, surface.normal, surface.viewDepth * ubo.light_grid.w,
                                surface.rayFlags);
    vec3 toward  = (target - base) - ray.origin;
    float slant  = dot(surface.normal, toward) * inversesqrt(max(dot(toward, toward), 1.0e-6));
    ray.origin  += surface.normal * (POINT_SHADOW_SLANT_LIFT * sqrt(max(1.0 - (slant * slant), 0.0)));
    toward       = (target - base) - ray.origin;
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

    bool blocked = modelLightBlocked(light, start, direction, length);
    if (blocked) {
        ++pointRaysModel;
    } else {
        ++pointRaysLit;
        pointRayLitSteps += steps;
    }
    return blocked;
}
