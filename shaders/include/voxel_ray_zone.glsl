const vec3 VOXEL_RAY_REACH = vec3(416.0, 480.0, 416.0);
const vec3 VOXEL_RAY_FADE  = vec3(32.0, 16.0, 32.0);

vec3 voxelsFromWorld(vec3 world) {
    return (world - ubo.light_grid.xyz) * ubo.light_grid.w;
}

float voxelRayZone(vec3 voxels) {
    vec3 fromEye = abs(voxels - ubo.occupancy_eye.xyz);
    vec3 inside  = clamp((VOXEL_RAY_REACH - fromEye) / VOXEL_RAY_FADE, 0.0, 1.0);
    return inside.x * inside.y * inside.z;
}
