// The lines between points (point_links.comp.hlsl), a quad each that faces the
// camera. particle.frag.hlsl colours them.

ByteAddressBuffer lines : register(t0, space0);

cbuffer LinkBlock : register(b0, space1)
{
    float4x4 viewProjection;
    float4x4 model;
    // xyz: where the camera is, or with w = 1 (no perspective) the way it
    // looks.
    float4 eye;
    // How far a point of the world is along the view, in metres: dot with
    // (point, 1).
    float4 away;
    float4 tint; // a display's signal
    // x: how wide, in the world; y: a pixel's height there, at a clip w of 1;
    // z: brightness.
    float4 how;
};

#define PH_FOG_REG b1
#define PH_FOG_SPACE space1
#include "fog.hlsli"

// As particle_draw.hlsli's.
struct Output
{
    float4 color : TEXCOORD0;
    float3 at : TEXCOORD1;
    float4 fog : TEXCOORD2;
#ifdef PH_MARK
    nointerpolation uint number : TEXCOORD3;
#endif
    float4 position : SV_Position;
};

static const float2 kCorners[6] = {
    float2(0, -1), float2(1, -1), float2(0, 1),
    float2(0, 1), float2(1, -1), float2(1, 1)};

Output main(uint vertexId : SV_VertexID)
{
    const uint line40 = vertexId / 6 * 40;
    const float2 corner = kCorners[vertexId % 6];
    const uint4 first = lines.Load4(line40);
    const uint4 last = lines.Load4(line40 + 20);
    const uint2 rest = uint2(lines.Load(line40 + 16), lines.Load(line40 + 36));
    const float2 alphas = float2(f16tof32(rest.x >> 16), f16tof32(rest.y >> 16));

    Output output;
#ifdef PH_MARK
    output.number = vertexId / 6;
#endif
    // All of its corners or none: they share triangles.
    if (!(max(alphas.x, alphas.y) > 0.0)) {
        output.position = float4(2.0, 2.0, 2.0, 1.0);
        output.color = 0;
        output.at = 0;
        output.fog = 0;
        return output;
    }
    const float3 a = mul(model, float4(asfloat(first.xyz), 1.0)).xyz;
    const float3 b = mul(model, float4(asfloat(last.xyz), 1.0)).xyz;
    const bool atEnd = corner.x > 0.5;
    const float3 here = atEnd ? b : a;
    const uint2 bits = atEnd ? uint2(last.w, rest.y) : uint2(first.w, rest.x);
    float4 color = float4(f16tof32(bits.x), f16tof32(bits.x >> 16),
                          f16tof32(bits.y), f16tof32(bits.y >> 16)) * tint;

    // The soft edges take half of it. One thinner than two pixels would come
    // and go: two pixels' width, and as much fainter.
    float width = how.x;
    const float least = 2.0 * how.y * abs(mul(viewProjection, float4(here, 1.0)).w);
    if (width < least) {
        color.a *= width / least;
        width = least;
    }
    const float3 sight = eye.w > 0.5 ? eye.xyz : normalize(here - eye.xyz);
    const float3 side = cross(b - a, sight);
    const float reach = length(side);
    const float3 world = here +
        (reach > 1e-12 ? side / reach : 0.0) * (corner.y * 0.5 * width);

    output.position = mul(viewProjection, float4(world, 1.0));
    output.at = float3(corner.y * 0.5 + 0.5, 0.5, dot(away, float4(world, 1.0)));
    const float hidden = phFogCoverOf(world);
    output.fog = float4(phFogLightOf(world) * hidden, hidden);
    output.color = float4(pow(max(color.rgb, 0.0), 2.2) * how.z, saturate(color.a));
    return output;
}
