// The look of a fur (PhFurMaterial3d): each strand as MaterialX has hair, and
// what of the light gets so far down between the others.

#define PH_IRRADIANCE_TEX_REG t2
#define PH_IRRADIANCE_SMP_REG s2
#define PH_REFLECTION_TEX_REG t3
#define PH_REFLECTION_SMP_REG s3
#define PH_SHADOW_TEX_REG t4
#define PH_SHADOW_SMP_REG s4
#define PH_COOKIE_TEX_REG t5
#define PH_COOKIE_SMP_REG s5
#define PH_OCCLUSION_TEX_REG t6
#define PH_OCCLUSION_SMP_REG s6
#define PH_LIGHTS_REG t7
#include "pbr_surface.hlsli"

#define PH_FOG_REG b2
#define PH_FOG_SPACE space3
#include "fog.hlsli"
#include "blended.hlsli"
#include "hair.hlsli"

// How much of the fur light meets, from a place out along each axis and back, in
// metres for a square metre (fur_light.comp.hlsl).
Texture3D depthsAhead : register(t0, space2);
SamplerState depthsAheadSmp : register(s0, space2);
Texture3D depthsBehind : register(t1, space2);
SamplerState depthsBehindSmp : register(s1, space2);

cbuffer MaterialBlock : register(b0, space3)
{
    float4 cameraPos; // xyz
    float4 rootColor; // for a display
    float4 tipColor;  // w: how far up it begins, 0 to 1
    float4 looks;     // x=roughness along, y=and around, z=ior, w=cuticle angle
    float4 sheen;     // rgb: what its surface mirrors is tinted by, w: 1 to leave
                      // out the color each strand has of its own
    float4 thick;     // x: how many strands a straight way through all of the
                      // fur meets, y: how far up it stands, in metres, z: how
                      // much light goes on between the strands
    float4 depthCorner; // of those textures in the world, w: how wide a strand is
    float4 depthSize;   // w: 1 where they say how deep in the fur a place is
};

struct Input
{
    float4 place : TEXCOORD0;
    float4 way : TEXCOORD1;
    float along : TEXCOORD2;
    nointerpolation uint3 own : TEXCOORD3;
};

float3 wayOf(uint bits)
{
    const float2 at = float2(bits & 0xffff, bits >> 16) / 65535.0 * 2.0 - 1.0;
    float3 way = float3(at, 1.0 - abs(at.x) - abs(at.y));
    const float under = max(-way.z, 0.0);
    way.xy += float2(way.x >= 0.0 ? -under : under, way.y >= 0.0 ? -under : under);
    return normalize(way);
}

// How many strands light meets that goes to `at` from each way along the axes.
struct Depths
{
    float3 ahead;
    float3 behind;
    float from(float3 way)
    {
        return dot(way * way, float3(way.x > 0.0 ? ahead.x : behind.x,
                                     way.y > 0.0 ? ahead.y : behind.y,
                                     way.z > 0.0 ? ahead.z : behind.z));
    }
};

Depths depthsAt(float3 at)
{
    const float3 uvw = (at - depthCorner.xyz) / depthSize.xyz;
    const float scale = 16.0 * depthCorner.w;
    Depths depths;
    depths.ahead = depthsAhead.SampleLevel(depthsAheadSmp, uvw, 0.0).rgb * scale;
    depths.behind = depthsBehind.SampleLevel(depthsBehindSmp, uvw, 0.0).rgb * scale;
    return depths;
}

float4 main(Input input) : SV_Target
{
    const float3 X = normalize(input.way.xyz);
    const float3 worldPos = input.place.xyz;
    const float3 V = normalize(cameraPos.xyz - worldPos);
    const float3 skin = wayOf(input.own.x);
    // A round strand, seen from in front of its band.
    const float3 facing = normalize(V - X * dot(V, X) + 1e-5 * skin);
    const float3 aside = normalize(cross(X, V) + 1e-5 * skin);
    const float across = clamp(input.place.w, -0.98, 0.98);
    const float3 N = normalize(aside * across + facing * sqrt(1.0 - across * across));

    const float3 tint =
        sheen.w != 0.0 ? (float3)1.0
                       : float3(input.own.y & 0xff, (input.own.y >> 8) & 0xff,
                                (input.own.y >> 16) & 0xff) *
                             (2.0 / 255.0);
    const float part = saturate((input.along - tipColor.w) / max(1.0 - tipColor.w, 1e-3));
    const float3 color = clamp(pow(saturate(lerp(rootColor.rgb, tipColor.rgb, part) *
                                            tint), (float3)2.2),
                               0.001, 0.98);
    PhHair hair;
    hair.absorption = phHairAbsorption(color, looks.y);
    hair.ior = looks.z;
    phHairRoughness(looks.x, looks.y, hair);
    hair.cuticleAngle = looks.w;
    hair.tintR = sheen.rgb;
    const PhHairSeen seen = phHairFrom(hair, N, X, V);

    // What is over it of the fur, straight up, and what each strand in the way
    // leaves of the light: more the lighter it is.
    const float over = thick.x * (1.0 - input.way.w);
    const float3 kept = thick.z * sqrt(color);
    // Of things further off than the fur itself is thick: what it does to itself
    // is worked out here, which a map of shadows is too coarse for.
    const bool isDraped = depthSize.w != 0.0;
    float clear = 1.5 * thick.y + 0.002;
    Depths depths = (Depths)0;
    float3 outward = skin;
    if (isDraped) {
        depths = depthsAt(worldPos);
        // Towards where there is less of it.
        outward = normalize(exp(-0.3 * depths.ahead) - exp(-0.3 * depths.behind) +
                            0.02 * skin + 1e-5 * facing);
        clear = min(0.5 * asfloat(input.own.z), 0.15 * max(depthSize.x, depthSize.z)) + 0.002;
    }

    const float open = lerp(1.0, phAmbientOcclusion(worldPos), 0.5);
    const float lamp = phLampOcclusion(open);
    float3 Lo = (float3)0.0;
    float3 shine = (float3)0.0;
    PhLightWalk walk = phLightsAt(worldPos);
    int i;
    while (phNextLight(walk, i))
    {
        PhLightSample light;
        if (!phSampleLight(i, worldPos, light))
            continue;
        const float3 L = light.L;
        const float rises = dot(outward, L);
        // The body is in the way of what comes from below, a little less so for
        // what stands out at its edge.
        const float around =
            isDraped ? 1.0 : smoothstep(-0.35, 0.15, rises + 0.25 * (input.way.w - 0.5));
        if (around <= 0.0)
            continue;
        const float past = phShadowCoarse(i, worldPos + L * clear);
        if (past <= 0.0)
            continue;
        const float meets = isDraped ? depths.from(L) : over / max(rises, 0.2);
        const float3 reaches = exp(-meets * (1.0 - kept)) * (around * past * lamp);
        const float3 single = phHairScatter(seen, L);
        // What has gone from strand to strand comes from all about: as much as
        // gives a thick fur about the brightness of a plain surface of its
        // color, over all the depths an eye sees down to.
        const float3 many = color * (isDraped ? 1.0 : 1.0 - exp(-0.7 * thick.x)) * thick.z *
                            (0.35 + 0.65 * saturate(rises)) * (2.0 - kept) / kHairPi;
        Lo += light.radiance * reaches * (single + many);
        shine += light.radiance * reaches * single;
    }

    const float3 faces = normalize(outward + 0.5 * facing);
    const float hidden = isDraped ? depths.from(faces) : over;
    const float3 above = exp(-0.5 * hidden * (1.0 - 0.85 * kept)) * open;
    const float3 around = phLightAround(faces) * color * phOpenTo(open, color);
    const float3 mirrored = phMirroredAround(worldPos, reflect(-V, N), sqrt(looks.x)) *
                            sheen.rgb * 0.05;
    Lo += (around + mirrored) * above;
    return phBlended(phFogged(Lo, worldPos), shine, worldPos, 1.0);
}
