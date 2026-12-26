#ifndef PH_TRANSMISSION_HLSLI
#define PH_TRANSMISSION_HLSLI

// What is seen through a surface that lets light pass, as glass and water do:
// the picture of what is behind it (PhSceneColor), read where the bent ray
// comes out again, and from as wide about there as the surface is rough. What
// is close behind a rough one stays sharp, for the light has not yet gone
// apart.
//
// Only what the camera sees unbent can be there, and nothing that is itself
// seen through.

#if !defined(PH_BEHIND_TEX_REG) || !defined(PH_BEHIND_SMP_REG) || \
    !defined(PH_BEHIND_DEPTH_TEX_REG) || !defined(PH_BEHIND_DEPTH_SMP_REG)
#error "define PH_BEHIND_ and PH_BEHIND_DEPTH_ TEX_REG and SMP_REG before including transmission.hlsli"
#endif
Texture2D behindMap : register(PH_BEHIND_TEX_REG, space2);
SamplerState behindSmp : register(PH_BEHIND_SMP_REG, space2);
// How far that is, in metres along the view; 0 where there is nothing. Of the
// whole target, of which the view may be a part.
Texture2D behindDepthMap : register(PH_BEHIND_DEPTH_TEX_REG, space2);
SamplerState behindDepthSmp : register(PH_BEHIND_DEPTH_SMP_REG, space2);

// As far as what is not there is taken to be, in metres.
#define PH_BEHIND_NOTHING 1e4

struct PhBehindView
{
    float4 rows[4]; // the world to x, y and w of the view, and to metres
    float4 area;    // where in the target it is, and how large, in pixels
};

// Where in the view a point is, from its corner at the top; z=w.
float3 phSpotOf(PhBehindView view, float3 world)
{
    const float4 at = float4(world, 1.0);
    const float w = dot(view.rows[2], at);
    return float3(0.5 + 0.5 * dot(view.rows[0], at) / w,
                  0.5 - 0.5 * dot(view.rows[1], at) / w, w);
}

float phMetresBehind(PhBehindView view, float2 spot)
{
    float2 whole;
    behindDepthMap.GetDimensions(whole.x, whole.y);
    const float2 pixel = clamp(floor(spot * view.area.zw), 0.0, view.area.zw - 1.0);
    const float metres =
        behindDepthMap.SampleLevel(behindDepthSmp, (view.area.xy + pixel + 0.5) / whole, 0.0).r;
    return metres > 0.0 ? metres : PH_BEHIND_NOTHING;
}

// One of the smaller copies, without its texels showing: weighted by a cubic
// B-spline, by four reads between them.
float4 phSmoothBehind(float2 spot, float level)
{
    float2 size;
    float levels;
    behindMap.GetDimensions((uint)level, size.x, size.y, levels);
    const float2 at = spot * size - 0.5;
    const float2 corner = floor(at);
    const float2 f = at - corner;
    const float2 g = 1.0 - f;
    const float2 w0 = g * g * g / 6.0;
    const float2 w1 = 2.0 / 3.0 - 0.5 * f * f * (2.0 - f);
    const float2 w3 = f * f * f / 6.0;
    const float2 w2 = 1.0 - w0 - w1 - w3;
    const float2 low = (corner - 0.5 + w1 / (w0 + w1)) / size;
    const float2 high = (corner + 1.5 + w3 / (w2 + w3)) / size;
    return ((behindMap.SampleLevel(behindSmp, float2(low.x, low.y), level) * (w0.x + w1.x) +
             behindMap.SampleLevel(behindSmp, float2(high.x, low.y), level) * (w2.x + w3.x)) *
                (w0.y + w1.y) +
            (behindMap.SampleLevel(behindSmp, float2(low.x, high.y), level) * (w0.x + w1.x) +
             behindMap.SampleLevel(behindSmp, float2(high.x, high.y), level) * (w2.x + w3.x)) *
                (w2.y + w3.y));
}

// `wide` pixels, the standard deviation, about `spot`.
float4 phWideBehind(float2 spot, float wide)
{
    // That of the B-spline over a level, by its texels.
    const float level = log2(max(wide, 1e-3) / 0.65);
    if (level <= 0.0)
    {
        const float4 sharp = behindMap.SampleLevel(behindSmp, spot, 0.0);
        return wide < 0.05 ? sharp : lerp(sharp, phSmoothBehind(spot, 0.0), exp2(level));
    }
    float2 size;
    float levels;
    behindMap.GetDimensions(0, size.x, size.y, levels);
    const float held = min(level, levels - 1.0);
    return lerp(phSmoothBehind(spot, floor(held)), phSmoothBehind(spot, ceil(held)), frac(held));
}

// How wide what is `apart` metres behind a point is spread, in pixels, when
// light that comes through goes apart by `spread` a metre.
float phSpreadBehind(PhBehindView view, float w, float spread, float apart)
{
    const float pixels =
        length(view.rows[1].xyz) * 0.5 * view.area.w / (w + length(view.rows[2].xyz) * apart);
    return min(spread * apart * pixels, 0.25 * view.area.w);
}

// The way to the eye, which without perspective is the same everywhere.
float3 phBackToEye(PhBehindView view, float3 V)
{
    return dot(view.rows[2].xyz, view.rows[2].xyz) > 1e-12 ? V : -view.rows[3].xyz;
}

// Where to read what is behind at `spot`: there, or in the middle of its pixel
// where one beside it is of something before the surface.
float2 phClearOf(PhBehindView view, float2 spot, float metres)
{
    const float2 corner = floor(spot * view.area.zw - 0.5) + 0.5;
    bool clear = true;
    for (int i = 0; i < 4; ++i)
        clear = clear && phMetresBehind(view, saturate((corner + float2(i & 1, i >> 1)) /
                                                       view.area.zw)) >= metres;
    return clear ? spot
                 : (min(floor(spot * view.area.zw), view.area.zw - 1.0) + 0.5) / view.area.zw;
}

// `V` points to the eye, `N` faces it. `thickness` is how far the ray goes
// inside, in metres; at 0 it is a pane so thin that nothing moves.
float4 phSeenBehind(PhBehindView view, float3 worldPos, float3 N, float3 V, float roughness,
                    float ior, float thickness)
{
    const float metres = dot(view.rows[3], float4(worldPos, 1.0));
    const float3 bent = refract(-phBackToEye(view, V), N, 1.0 / ior) * thickness;

    // What stands in front of the surface is not behind it: less bent, then.
    float2 spot = saturate(phSpotOf(view, worldPos).xy);
    for (int i = 0; i < 4 && thickness > 0.0; ++i)
    {
        const float3 there = phSpotOf(view, worldPos + bent * (1.0 - 0.25 * i));
        if (there.z > 0.0 && phMetresBehind(view, saturate(there.xy)) >= metres * 0.99)
        {
            spot = phClearOf(view, saturate(there.xy), metres * 0.99);
            break;
        }
    }

    // Both its sides are rough, each turning a ray by its facets' slope times
    // how much more the glass bends than air.
    const float spread = roughness * roughness * (ior - 1.0);
    if (spread < 1e-4)
        return phWideBehind(spot, 0.0);
    const float w = dot(view.rows[2], float4(worldPos, 1.0));
    float wide =
        phSpreadBehind(view, w, spread, max(phMetresBehind(view, spot) - metres, 0.0));
    // Beside something near it is less wide, or that would shine through.
    const float reach = wide;
    float sum = wide;
    float count = 1.0;
    for (int k = 0; k < 8 && reach > 0.5; ++k)
    {
        float2 way;
        sincos((k + 0.5) * 0.78539816, way.y, way.x);
        const float2 beside = saturate(spot + way * reach / view.area.zw);
        const float far = phMetresBehind(view, beside);
        if (far < metres * 0.99)
            continue;
        sum += min(phSpreadBehind(view, w, spread, far - metres), reach);
        count += 1.0;
    }
    return phWideBehind(spot, sum / count);
}

// What is left of white light after `thickness` metres of something that
// leaves `color` of it after `depth` metres; at a depth of 0 it is as if there
// were just that much.
float3 phLeftOfLight(float3 color, float depth, float thickness)
{
    return depth > 0.0 ? pow(max(color, 1e-4), thickness / depth) : color;
}

#endif // PH_TRANSMISSION_HLSLI
