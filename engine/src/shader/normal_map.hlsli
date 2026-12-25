#ifndef PH_NORMAL_MAP_HLSLI
#define PH_NORMAL_MAP_HLSLI

// A sample of a normal map as a direction. One in blocks of two channels (BC5,
// what an exported project has of them) has no blue, which no other normal map
// is without: z is then what makes the direction one long.
float3 phNormalOf(float3 sampled)
{
    float3 normal = sampled * 2.0 - 1.0;
    if (sampled.z <= 0.0)
        normal.z = sqrt(saturate(1.0 - dot(normal.xy, normal.xy)));
    return normal;
}

// The way a surface faces where its normal map leans it: `normal` the way it
// faces by itself, `lean` what the map says (x the way the picture goes to the
// right, y the way it goes up). On a frame from screen-space derivatives, so a
// mesh needs no authored tangents; not to be asked for where neighbouring
// pixels may not go along.
float3 phLeantNormal(float3 normal, float3 position, float2 uv, float3 lean)
{
    const float3 x = ddx(position);
    const float3 y = ddy(position);
    const float2 uvX = ddx(uv);
    const float2 uvY = ddy(uv);
    // Seen from behind, or mirrored, the picture goes the other way round.
    const bool turned = uvX.x * uvY.y - uvX.y * uvY.x < 0.0;
    float3 right = x * uvY.y - y * uvX.y;
    float3 up = x * uvY.x - y * uvX.x;
    if (turned)
    {
        right = -right;
        up = -up;
    }
    float3 across = cross(normal, right);
    const float wide = dot(right, right);
    const float high = dot(across, across);
    // The same everywhere on the pixel's surroundings: no direction to lean in.
    if (wide <= 0.0 || high <= 0.0)
        return normal;
    right /= sqrt(wide);
    across /= sqrt(high);
    if (dot(across, up) < 0.0)
        across = -across;
    const float3 leant = right * lean.x + across * lean.y + normal * lean.z;
    const float size = dot(leant, leant);
    return size > 0.0 ? leant / sqrt(size) : normal;
}

// Along the surface, normalized and at right angles: x the way the texture's
// picture goes to the right, y the way it goes up, z the way it faces. A normal
// map's lean is told in these. Any way there is where the texture is the same
// all over.
float3x3 phAlongTexture(float3 normal, float3 position, float2 uv)
{
    const float3 x = ddx(position);
    const float3 y = ddy(position);
    const float2 uvX = ddx(uv);
    const float2 uvY = ddy(uv);
    // Seen from behind, or mirrored, the picture goes the other way round.
    const bool turned = uvX.x * uvY.y - uvX.y * uvY.x < 0.0;
    float3 right = x * uvY.y - y * uvX.y;
    if (turned)
        right = -right;
    right -= normal * dot(normal, right);
    float wide = dot(right, right);
    if (wide <= 0.0)
    {
        right = cross(abs(normal.y) < 0.9 ? float3(0.0, 1.0, 0.0)
                                          : float3(1.0, 0.0, 0.0),
                      normal);
        wide = dot(right, right);
    }
    right = wide > 0.0 ? right / sqrt(wide) : float3(1.0, 0.0, 0.0);
    float3 up = x * uvY.x - y * uvX.x;
    if (turned)
        up = -up;
    const float3 across = cross(normal, right);
    return float3x3(right, dot(across, up) < 0.0 ? -across : across, normal);
}

#endif
