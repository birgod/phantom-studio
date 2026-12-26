#ifndef PH_MOTION_PATH_HLSLI
#define PH_MOTION_PATH_HLSLI

// Where nothing was drawn, in what a half float holds.
static const float kNothing = 60000.0;

// Where in the picture, -1 to 1, a point was that is seen at `now` so many
// metres along the view, 0 for nothing at all (phMotionPath).
float2 phWasAt(float4 start[3], float4 along[3], float2 now, float metres)
{
    const float3 at = float3(now, 1.0);
    const float3 far = float3(dot(along[0].xyz, at), dot(along[1].xyz, at), dot(along[2].xyz, at));
    const float3 near = float3(dot(start[0].xyz, at), dot(start[1].xyz, at), dot(start[2].xyz, at));
    // Nothing is infinitely far: only turning the camera moves it.
    const float3 before = metres > 0.0 ? near + metres * far
                                       : (dot(far, far) > 0.0 ? far * kNothing + near : near);
    // What the camera has passed was at its edge.
    return before.xy / max(before.z, 1e-3);
}

// How far it came, by itself where `moved` (mesh_motion.frag.hlsl's) is of it
// and not of something else that is behind it.
float2 phCame(float4 start[3], float4 along[3], float2 now, float metres, float4 moved)
{
    if (metres > 0.0 && moved.w > 0.5 && abs(moved.z - metres) < 0.01 + 0.01 * metres)
        return moved.xy;
    return now - phWasAt(start, along, now, metres);
}

#endif // PH_MOTION_PATH_HLSLI
