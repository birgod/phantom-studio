// Gaussian splats (3D Gaussian Splatting), one per instance, as a quad of a
// triangle strip that covers three standard deviations of its projection
// (EWA splatting, Zwicker et al. 2001). Instances come in the order the
// sorter put them, farthest first, so blending them over each other is
// right.
//
// A splat is 64 bytes (PhGaussianSplatResource): position and opacity, the
// covariance's xx xy xz yy, its yz zz, its colour. Its higher spherical
// harmonics are halves, `shStride` words a splat, coefficient by
// coefficient, red green blue.

ByteAddressBuffer splats : register(t0, space0);
ByteAddressBuffer harmonics : register(t1, space0);
ByteAddressBuffer order : register(t2, space0);

cbuffer SplatBlock : register(b0, space1)
{
    float4x4 mvp;
    // xy: the viewport in pixels.
    float4 viewport;
    // xyz: the camera in the splats' own space; w: the degree of harmonics
    // drawn.
    float4 camera;
    // x: how much bigger than they are (1); y: words of harmonics a splat;
    // z: which picture of the masks it is.
    float4 params;
    float4x4 model;
};

#define PH_FOG_REG b1
#define PH_FOG_SPACE space1
#include "fog.hlsli"
#ifdef PH_MARK
#include "mark_share.hlsli"
#endif

struct Input
{
    uint vertexId : SV_VertexID;
    uint instanceId : SV_InstanceID;
};

struct Output
{
    float4 color : TEXCOORD0;
    // Where in the splat, in its standard deviations along its axes.
    float2 offset : TEXCOORD1;
#ifdef PH_MARK
    nointerpolation uint2 number : TEXCOORD2;
#endif
    float4 position : SV_Position;
};

float harmonic(uint splat, uint index)
{
    uint word = harmonics.Load((splat * (uint)params.y + index / 2) * 4);
    return f16tof32((index & 1) ? (word >> 16) : (word & 0xffff));
}

float3 coefficient(uint splat, uint k)
{
    return float3(harmonic(splat, k * 3), harmonic(splat, k * 3 + 1),
                  harmonic(splat, k * 3 + 2));
}

// What the higher harmonics add to the colour seen along `d`, as 3DGS
// evaluates them.
float3 shading(uint splat, float3 d, int degree)
{
    float3 sum = 0;
    if (degree < 1)
        return sum;
    float x = d.x, y = d.y, z = d.z;
    sum += 0.4886025 * (-y * coefficient(splat, 0) + z * coefficient(splat, 1)
                        - x * coefficient(splat, 2));
    if (degree < 2)
        return sum;
    float xx = x * x, yy = y * y, zz = z * z;
    sum += 1.0925484 * x * y * coefficient(splat, 3)
         - 1.0925484 * y * z * coefficient(splat, 4)
         + 0.3153916 * (2.0 * zz - xx - yy) * coefficient(splat, 5)
         - 1.0925484 * x * z * coefficient(splat, 6)
         + 0.5462742 * (xx - yy) * coefficient(splat, 7);
    if (degree < 3)
        return sum;
    sum += -0.5900436 * y * (3.0 * xx - yy) * coefficient(splat, 8)
         + 2.8906114 * x * y * z * coefficient(splat, 9)
         - 0.4570458 * y * (4.0 * zz - xx - yy) * coefficient(splat, 10)
         + 0.3731763 * z * (2.0 * zz - 3.0 * xx - 3.0 * yy) * coefficient(splat, 11)
         - 0.4570458 * x * (4.0 * zz - xx - yy) * coefficient(splat, 12)
         + 1.4453057 * z * (xx - yy) * coefficient(splat, 13)
         - 0.5900436 * x * (xx - 3.0 * yy) * coefficient(splat, 14);
    return sum;
}

Output main(Input input)
{
    Output output;
    const uint index = order.Load(input.instanceId * 4);
    const uint base = index * 64;
    const float4 positionOpacity = asfloat(splats.Load4(base));
    const float4 covA = asfloat(splats.Load4(base + 16));
    const float4 covB = asfloat(splats.Load4(base + 32));
    const float4 color = asfloat(splats.Load4(base + 48));

    const float4 clip = mul(mvp, float4(positionOpacity.xyz, 1.0));
    // Behind the camera, or at it: nothing (outside every clip plane).
    output.position = float4(2.0, 2.0, 2.0, 1.0);
    output.color = 0;
    output.offset = 0;
#ifdef PH_MARK
    output.number = uint2(index ^ pcg((uint)params.w), (uint)params.z);
#endif
    if (clip.w <= 1e-4)
        return output;
    const float2 ndc = clip.xy / clip.w;
    // Far off screen: its centre past what any splat reaches.
    if (any(abs(ndc) > 1.3))
        return output;

    // How the screen moves (in pixels) as the splat's centre does: the
    // projection's derivative, from the matrix's rows, whatever kind of
    // projection and handedness.
    const float2 half = 0.5 * viewport.xy;
    const float3 r0 = float3(mvp[0][0], mvp[0][1], mvp[0][2]);
    const float3 r1 = float3(mvp[1][0], mvp[1][1], mvp[1][2]);
    const float3 r3 = float3(mvp[3][0], mvp[3][1], mvp[3][2]);
    const float3 jx = (r0 - ndc.x * r3) * (half.x / clip.w);
    const float3 jy = (r1 - ndc.y * r3) * (half.y / clip.w);

    const float s2 = params.x * params.x;
    const float3x3 sigma = s2 * float3x3(covA.x, covA.y, covA.z,
                                         covA.y, covA.w, covB.x,
                                         covA.z, covB.x, covB.y);
    const float3 sx = mul(sigma, jx);
    const float3 sy = mul(sigma, jy);
    // Its covariance on the screen, widened by a little under a pixel so the
    // smallest splats still cover one (the 3DGS low-pass).
    const float a = dot(jx, sx) + 0.3;
    const float b = dot(jx, sy);
    const float c = dot(jy, sy) + 0.3;
    const float mid = 0.5 * (a + c);
    const float radius = sqrt(max(mid * mid - (a * c - b * b), 0.0));
    const float major = mid + radius;
    const float minor = max(mid - radius, 0.1);
    float2 along = abs(b) > 1e-6 ? normalize(float2(b, major - a))
                                 : (a >= c ? float2(1, 0) : float2(0, 1));
    const float2 across = float2(-along.y, along.x);

    // Three standard deviations either way, as a strip: (-,-) (+,-) (-,+) (+,+).
    const float2 corner = float2((input.vertexId & 1) ? 3.0 : -3.0,
                                 (input.vertexId & 2) ? 3.0 : -3.0);
    const float2 pixels = corner.x * sqrt(major) * along
                        + corner.y * sqrt(minor) * across;
    output.position = clip;
    output.position.xy += pixels / half * clip.w;
    output.offset = corner;

#ifdef PH_MARK
    output.color = float4(0.0, 0.0, 0.0, positionOpacity.w);
#else
    // Its colour seen from where the camera is, then into the linear light
    // the target holds: the colours were trained in the display's encoding,
    // which the post chain puts back with the same 2.2.
    const float3 seen = color.rgb + shading(index,
        normalize(positionOpacity.xyz - camera.xyz), (int)camera.w);
    const float3 world = mul(model, float4(positionOpacity.xyz, 1.0)).xyz;
    output.color = float4(phFogged(pow(max(seen, 0.0), 2.2), world), positionOpacity.w);
#endif
    return output;
}
