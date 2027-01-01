// The look of a water surface (PhWaterMaterial3d): what is under it, bent and
// the dimmer the deeper it is, what it mirrors, and foam. The mesh gives its
// large shape; how it faces at a pixel comes from the pictures of its waves.

#define PH_IRRADIANCE_TEX_REG t6
#define PH_IRRADIANCE_SMP_REG s6
#define PH_REFLECTION_TEX_REG t7
#define PH_REFLECTION_SMP_REG s7
#define PH_SHADOW_TEX_REG t8
#define PH_SHADOW_SMP_REG s8
#define PH_COOKIE_TEX_REG t9
#define PH_COOKIE_SMP_REG s9
#define PH_OCCLUSION_TEX_REG t10
#define PH_OCCLUSION_SMP_REG s10
#define PH_LIGHTS_REG t11
#define PH_SURFACE_TRANSMISSION
#include "pbr_surface.hlsli"
#include "facing.hlsli"

#define PH_FOG_REG b2
#define PH_FOG_SPACE space3
#include "fog.hlsli"
#include "blended.hlsli"

#define PH_BEHIND_TEX_REG t4
#define PH_BEHIND_SMP_REG s4
#define PH_BEHIND_DEPTH_TEX_REG t5
#define PH_BEHIND_DEPTH_SMP_REG s5
#include "transmission.hlsli"

Texture2D ripples : register(t0, space2);
SamplerState ripplesSmp : register(s0, space2);
Texture2D slopeA : register(t1, space2);
SamplerState slopeSmpA : register(s1, space2);
Texture2D slopeB : register(t2, space2);
SamplerState slopeSmpB : register(s2, space2);
Texture2D slopeC : register(t3, space2);
SamplerState slopeSmpC : register(s3, space2);

cbuffer MaterialBlock : register(b0, space3)
{
    float4 cameraPos;  // xyz, w=facing
    float4 waterColor; // rgb, w=clarity in metres
    float4 foamColor;  // rgb, w=how much there is of it
    float4 looks;      // x=roughness, y=ior, z=how far it bends what is under it,
                       // w: 1 that is there
    float4 tiles;      // xyz: the sides of the tiles of waves, w: 1 there are any
    float4 sizes;      // xy: the water's, z: 1 there are ripples, w: how deep
                       // the foam at the shore is, in metres
    float4 normalX;    // the rows that take a normal of the mesh to the world
    float4 normalY;
    float4 normalZ;
    float4 behindRows[4]; // PhSpotView
    float4 behindArea;
};

struct Input
{
    float3 worldPos : TEXCOORD0;
    float3 worldNormal : TEXCOORD1;
    float2 texCoord : TEXCOORD2; // metres along the water, before the waves
    float4 vertexColor : TEXCOORD3;
    bool frontFace : SV_IsFrontFace;
};

float hashed(float2 at)
{
    const float3 p = frac(float3(at.xyx) * 0.1031);
    const float3 q = p + dot(p, p.yzx + 33.33);
    return frac((q.x + q.y) * q.z);
}

float speckle(float2 at)
{
    const float2 corner = floor(at), f = at - corner;
    const float2 u = f * f * (3.0 - 2.0 * f);
    return lerp(lerp(hashed(corner), hashed(corner + float2(1, 0)), u.x),
                lerp(hashed(corner + float2(0, 1)), hashed(corner + float2(1, 1)), u.x), u.y);
}

// Bubbles, finer ones among them, each let go where a pixel has several.
float bubbles(float2 at)
{
    const float wide = max(length(ddx(at)), length(ddy(at)));
    float sum = 0.0, of = 0.0, part = 1.0, size = 0.35;
    for (int i = 0; i < 4; ++i) {
        const float seen = saturate(1.5 - 2.0 * wide / size);
        sum += part * lerp(0.5, speckle(at / size + i * 17.0), seen);
        of += part;
        part *= 0.7;
        size *= 0.41;
    }
    return sum / of;
}

// Whether what is seen there stands before the water, or is out of the picture.
bool isBeforeWater(PhSpotView view, float2 spot, float surface)
{
    return any(spot != saturate(spot)) || phMetresBehind(view, saturate(spot)) < surface;
}

// Where the ray that is bent into the water at `from` meets what is in it, and
// after how many metres: by what the camera sees, in steps that are finer at
// first. `likely` is how far it goes if it is as deep there as straight ahead.
// What would be hidden behind something before the water is not known: the
// picture is squeezed towards that edge, so nothing is seen twice.
float2 metBelow(PhSpotView view, float3 from, float3 way, float likely, float longest,
                out float after)
{
    const float surface = dot(view.rows[3], float4(from, 1.0)) * 0.995;
    float before = 0.0;
    after = likely;
    for (int i = 1; i <= 16; ++i) {
        const float t = longest * pow(i / 16.0, 1.6);
        const float3 at = from + way * t;
        const float3 there = phSpotOf(view, at);
        if (there.z <= 0.0 || isBeforeWater(view, there.xy, surface))
            break;
        if (phMetresBehind(view, there.xy) <= dot(view.rows[3], float4(at, 1.0))) {
            float low = before, high = t;
            for (int k = 0; k < 6; ++k) {
                const float middle = 0.5 * (low + high);
                const float3 between = from + way * middle;
                if (phMetresBehind(view, saturate(phSpotOf(view, between).xy)) <=
                    dot(view.rows[3], float4(between, 1.0)))
                    high = middle;
                else
                    low = middle;
            }
            after = high;
            break;
        }
        before = t;
    }

    // How far the edge is, in shifts: at two of them it no longer matters.
    const float2 straight = phSpotOf(view, from).xy;
    const float2 shift = phSpotOf(view, from + way * after).xy - straight;
    float edge = 2.0;
    for (int j = 1; j <= 8; ++j) {
        if (!isBeforeWater(view, straight + shift * (j / 4.0), surface))
            continue;
        float low = (j - 1) / 4.0, high = j / 4.0;
        for (int k = 0; k < 5; ++k) {
            const float middle = 0.5 * (low + high);
            if (isBeforeWater(view, straight + shift * middle, surface))
                high = middle;
            else
                low = middle;
        }
        edge = low;
        break;
    }
    // What is left before the edge goes evenly from none to all of it.
    const float past = edge - 1.0;
    const float soft = 1.0 - abs(past);
    const float left = max(past, 0.0) + soft * soft * 0.25;
    return saturate(straight + shift * (edge - left));
}

float4 main(Input input, out uint covered : SV_Coverage) : SV_Target
{
    covered = 0xffffffffu;
    const float2 at = input.texCoord;
    // Averages of a slope and of its square: what is between them is too fine to
    // be seen, and makes the water duller.
    float2 steep = 0.0;
    float uneven = 0.0;
    float foam = 0.0;
    // Read whether or not there are any: shadercross counts what is read.
    const float4 a = slopeA.Sample(slopeSmpA, at / max(tiles.x, 1e-3));
    const float4 b = slopeB.Sample(slopeSmpB, at / max(tiles.y, 1e-3));
    const float4 c = slopeC.Sample(slopeSmpC, at / max(tiles.z, 1e-3));
    const float4 r = ripples.Sample(ripplesSmp, at / sizes.xy + 0.5);
    if (tiles.w > 0.5) {
        steep = a.xy + b.xy + c.xy;
        uneven = max(a.z - dot(a.xy, a.xy), 0.0) + max(b.z - dot(b.xy, b.xy), 0.0) +
                 max(c.z - dot(c.xy, c.xy), 0.0);
        // The smallest waves break up the foam of the others.
        foam = saturate(a.w + b.w * 0.7 + c.w * 0.2);
    }
    if (sizes.z > 0.5) {
        steep += r.yz;
        foam = saturate(foam + r.w);
    }
    const float3 leant = float3(-steep.x, 1.0, -steep.y);
    float3 N = normalize(float3(dot(normalX.xyz, leant), dot(normalY.xyz, leant),
                                dot(normalZ.xyz, leant)));
    const float3 V = normalize(cameraPos.xyz - input.worldPos);
    if (!phIsOutside(input.frontFace, cameraPos.w))
        N = -N;
    // A wave turned away from the eye is behind the one before it, which the
    // mesh is too coarse to have.
    const float facing = dot(N, V);
    if (facing < 0.02)
        N = normalize(N + V * (0.02 - facing));

    PhSpotView view;
    view.rows = behindRows;
    view.area = behindArea;
    const bool isThere = looks.w > 0.5;
    float4 behind = float4(0.0, 0.0, 0.0, 1.0);
    float deep = PH_BEHIND_NOTHING;
    float shallow = PH_BEHIND_NOTHING;
    if (isThere) {
        const float metres = dot(view.rows[3], float4(input.worldPos, 1.0));
        // Metres along the view to metres along the ray.
        const float slant = length(cameraPos.xyz - input.worldPos) / max(metres, 1e-4);
        const float2 straight = saturate(phSpotOf(view, input.worldPos).xy);
        const float under = max(phMetresBehind(view, straight) - metres, 0.0) * slant;
        // Leaning less the less it is asked to bend.
        const float3 into = -phBackToEye(view, V);
        const float3 way = normalize(lerp(into, refract(into, N, 1.0 / looks.y), looks.z));
        // As far down as what is straight ahead.
        const float likely = under * min(abs(into.y) / max(abs(way.y), 0.05), 1.0);
        const float2 spot = metBelow(view, input.worldPos, way, likely,
                                     clamp(under * 1.3, 0.05, 12.0), deep);
        if (under > 12.0)
            deep = under;
        behind = phWideBehind(phClearOf(view, spot, metres * 0.995), 0.0);
        shallow = under * abs(V.y);
    }

    // The colour is of what goes furthest through it; the others go sooner.
    const float3 color = max(waterColor.rgb, 1e-4);
    const float3 hue = clamp(color / max(color.r, max(color.g, color.b)), 0.02, 1.0) * 0.6;
    const float3 left = pow(hue, deep / max(waterColor.w, 1e-3));
    const float most = max(left.r, max(left.g, left.b));

    if (sizes.w > 0.0)
        foam = saturate(foam + 0.8 * saturate(1.0 - shallow / sizes.w) *
                                   saturate(shallow / (0.1 * sizes.w)));
    foam *= foamColor.w;
    // Thin foam is a few bubbles, and not a veil.
    const float fine = bubbles(at) + 0.12;
    const float white =
        foam > 0.0 ? smoothstep(1.0 - foam, 1.45 - foam * 0.6, fine) : 0.0;

    PhPbrSurface surface;
    surface.baseColor = lerp(color, foamColor.rgb, white);
    surface.metalness = 0.0;
    const float alpha = looks.x * looks.x;
    surface.roughness = lerp(sqrt(sqrt(saturate(alpha * alpha + min(2.0 * uneven, 0.25)))), 0.9,
                             white);
    surface.diffuseRoughness = 0.0;
    surface.specularWeight = 1.0;
    surface.specularIor = looks.y;
    surface.specularColor = (float3)1.0;
    surface.coatWeight = 0.0;
    surface.coatRoughness = 0.0;
    surface.coatIor = 1.5;
    surface.coatDarkening = 0.0;
    surface.coatColor = (float3)1.0;
    surface.filmWeight = 0.0;
    surface.filmThickness = 0.0;
    surface.filmIor = 1.5;
    surface.coatNormal = N;
    surface.fuzzWeight = 0.0;
    surface.fuzzColor = (float3)0.0;
    surface.fuzzRoughness = 0.5;
    surface.anisotropy = 0.0;
    surface.tangent = float3(1.0, 0.0, 0.0);
    surface.retroreflection = 0.0;
    surface.thin = 0.0;
    surface.thinColor = (float3)0.0;
    surface.thinThrough = 0.0;
    surface.occlusion = 1.0;
    surface.normal = N;
    surface.emission = (float3)0.0;
    surface.pane = 0.0;
    surface.paneLeaves = (float3)1.0;
    // What is lost on the way back up is seen as the water's own colour.
    surface.transmission = most * (1.0 - white);
    const float cover = phFogCoverOf(input.worldPos);
    surface.behind = max(behind.rgb - phFogLightOf(input.worldPos) * cover, 0.0) /
                     max(1.0 - cover, 1e-3) * (left / max(most, 1e-4));
    surface = phDecoratedPbr(surface, input.worldPos);
    const float3 shaded =
        phFogged(phShadeDecorated(surface, input.worldPos, V), input.worldPos);
    // As phShadeThrough has it: nothing blends this.
    const float through = dot(phSentThrough, (float3)(1.0 / 3.0)) * (1.0 - cover);
    return float4(shaded, 1.0 - through * (1.0 - behind.a));
}
