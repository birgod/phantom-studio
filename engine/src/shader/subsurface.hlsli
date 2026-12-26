#ifndef PH_SUBSURFACE_HLSLI
#define PH_SUBSURFACE_HLSLI

// Light that comes out of a surface beside where it went in, as of skin, wax
// and marble. What each point of such surfaces gets is drawn first (rgb, and in
// a the metres along the view, 0 where there is none), and every point gathers
// it from about itself, the further the less: Burley's fit of what light does
// inside something deep (Christensen and Burley 2015). Each colour goes its own
// way far.

#include "view_spot.hlsli"

#if !defined(PH_GIVEN_TEX_REG) || !defined(PH_GIVEN_SMP_REG)
#error "define PH_GIVEN_TEX_REG and PH_GIVEN_SMP_REG before including subsurface.hlsli"
#endif
Texture2D givenMap : register(PH_GIVEN_TEX_REG, space2);
SamplerState givenSmp : register(PH_GIVEN_SMP_REG, space2);

#define PH_SUBSURFACE_READS 32

// The fit's length for light that goes `radius` metres before it is turned, in
// something that sends back `color` of it.
float3 phScatterLength(float3 color, float3 radius)
{
    const float3 off = saturate(color) - 0.8;
    return max(radius, 1e-6) / (1.9 - saturate(color) + 3.5 * off * off);
}

// How much of it comes out `far` metres off, a square metre.
float3 phScatterAt(float3 lengths, float far)
{
    const float3 by = max(far, 1e-6) / lengths;
    return (exp(-by) + exp(-by / 3.0)) / (8.0 * 3.14159265 * lengths * max(far, 1e-6));
}

// Within how far as much as `share` of it does, by lengths.
float phScatterWithin(float share)
{
    const float u = 1.0 - share;
    const float g = 1.0 + 4.0 * u * (2.0 * u + sqrt(1.0 + 4.0 * u * u));
    const float n = pow(g, -1.0 / 3.0);
    return 3.0 * log((1.0 + g * n * n + n) / (4.0 * u));
}

// The light that comes out at a point, `own` what it gets itself.
float3 phScattered(PhSpotView view, float3 worldPos, float3 own, float3 lengths)
{
    const float metres = dot(view.rows[3], float4(worldPos, 1.0));
    const float3 spot = phSpotOf(view, worldPos);
    const float scale = phPixelsPerMetre(view, spot.z, 0.0);
    const float longest = max(lengths.r, max(lengths.g, lengths.b));
    // Nine tenths come out within three and a half lengths.
    const float wide = 3.5 * longest * scale;
    if (spot.z <= 0.0 || wide < 0.5)
        return own;
    float2 whole;
    givenMap.GetDimensions(whole.x, whole.y);
    const float2 here = spot.xy * view.area.zw;
    const float2 pixel = floor(here);
    // Turned another way at each pixel, so that no pattern shows.
    const float turn =
        6.2831853 * frac(52.9829189 * frac(dot(pixel, float2(0.06711056, 0.00583715))));
    float3 sum = (float3)0.0;
    float3 total = (float3)0.0;
    for (int k = 0; k < PH_SUBSURFACE_READS; ++k)
    {
        const float far = phScatterWithin((k + 0.5) / PH_SUBSURFACE_READS) * longest;
        float2 way;
        sincos(turn + k * 2.39996323, way.y, way.x);
        const float2 there = floor(here + way * far * scale);
        if (any(there < 0.0) || any(there >= view.area.zw))
            continue;
        const float4 given =
            givenMap.SampleLevel(givenSmp, (there + 0.5) / whole, 0.0);
        if (given.a <= 0.0)
            continue;
        // What is before or behind it is further than it looks.
        const float deep = given.a - metres;
        // Well before or behind there is air between, and nothing goes across.
        const float joined = saturate(2.0 - abs(deep) / (2.0 * longest));
        const float3 weight = phScatterAt(lengths, sqrt(far * far + deep * deep)) /
                              phScatterAt((float3)longest, far) * joined;
        sum += given.rgb * weight;
        total += weight;
    }
    // Less than half a read is no measure.
    const float3 sure = saturate(total * 2.0);
    return lerp(own, sum / max(total, 1e-6), sure);
}

#endif // PH_SUBSURFACE_HLSLI
