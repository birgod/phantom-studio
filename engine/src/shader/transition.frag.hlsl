// Mix two pictures of the same place: the one going out and the one coming in.
//
// Both were drawn alpha-over onto transparent black, so they are premultiplied
// -- and a premultiplied mix is exact for content with holes in it, where
// fading two layers' opacities against each other lets what is behind show
// through halfway. The pipeline composites the result premultiplied.

#include "colorspace.hlsli"

Texture2D fromMap : register(t0, space2);
SamplerState fromSmp : register(s0, space2);
Texture2D toMap : register(t1, space2);
SamplerState toSmp : register(s1, space2);
// Of a Pattern; otherwise whatever there is.
Texture2D patternMap : register(t2, space2);
SamplerState patternSmp : register(s2, space2);

cbuffer TransitionBlock : register(b0, space3)
{
    float4 params;     // x: progress 0..1, y: opacity, z: softness, w: grain
    float4 way;        // xy: cosine and sine, z: width by height, w: height
    float4 through;    // the colour of a Dip, as seen on screen
    // x: 1 when the pictures hold linear light, y: 1 when the target takes it.
    // The two agree whenever the pictures are drawn as their canvas is.
    // z: the transition (PhTransition), w: 1 when it is reversed.
    int4 colorSpaces;
};

static const int kDissolve = 2;
static const int kWipe = 3;
static const int kSlide = 4;
static const int kPush = 5;
static const int kIris = 6;
static const int kDip = 7;
static const int kPattern = 8;

struct Input
{
    float2 texCoord : TEXCOORD0;
};

// A premultiplied colour in the target's terms, its coverage divided out
// around the conversion.
float4 toTarget(float4 color)
{
    const bool sourceLinear = colorSpaces.x != 0;
    const bool targetLinear = colorSpaces.y != 0;
    if (sourceLinear == targetLinear)
        return color;
    float alpha = saturate(color.a);
    float3 rgb = alpha > 0.0 ? color.rgb / alpha : color.rgb;
    rgb = targetLinear ? pow(max(rgb, 0.0), 2.2)
                       : pow(toneMapToSdr(rgb), 1.0 / 2.2);
    return float4(rgb * alpha, alpha);
}

float hashOf(int2 cell)
{
    uint2 v = (uint2)cell * uint2(1597334673u, 3812015801u);
    uint h = v.x ^ v.y;
    h = (h ^ (h >> 16)) * 0x45d9f3bu;
    h = (h ^ (h >> 16)) * 0x45d9f3bu;
    h ^= h >> 16;
    return (float)(h & 0xffffffu) / 16777215.0;
}

// When a place changes: 0 is first and 1 last. uv goes down, the angle up.
float turnOf(float2 uv, int kind)
{
    float2 place = (uv - 0.5) * float2(way.z, 1.0);
    if (kind == kWipe)
    {
        float2 to = float2(way.x, -way.y);
        float reach = abs(to.x) * way.z + abs(to.y);
        return dot(place, to) / reach + 0.5;
    }
    if (kind == kIris)
        return length(place) / (0.5 * length(float2(way.z, 1.0)));
    if (kind == kDissolve)
        return hashOf((int2)floor(uv * float2(way.z, 1.0) * way.w /
                                  params.w));
    float3 pattern = patternMap.Sample(patternSmp, uv).rgb;
    return saturate(dot(pattern, float3(0.299, 0.587, 0.114)));
}

bool isInside(float2 uv) { return all(uv >= 0.0) && all(uv <= 1.0); }

float4 main(Input input) : SV_Target
{
    const float2 uv = input.texCoord;
    const float progress = saturate(params.x);
    const int kind = colorSpaces.z;

    // Read here, whichever way it goes: what a pixel's neighbours read decides
    // how finely.
    float2 along = float2(way.x / max(way.z, 1e-6), -way.y);
    along /= max(max(abs(along.x), abs(along.y)), 1e-6);
    const bool moves = kind == kSlide || kind == kPush;
    const float2 toUv = moves ? uv + along * (1.0 - progress) : uv;
    const float2 fromUv = kind == kPush ? uv - along * progress : uv;
    const float4 from = fromMap.Sample(fromSmp, fromUv);
    const float4 to = toMap.Sample(toSmp, toUv);
    float turn = turnOf(uv, kind);
    const float pixel = kind == kWipe || kind == kIris ? fwidth(turn) : 0.0;

    float4 mixed;
    if (moves)
    {
        mixed = isInside(toUv) ? to
                : isInside(fromUv) ? from : (float4)0.0;
    }
    else if (kind == kDip)
    {
        float3 seen = colorSpaces.x != 0 ? pow(max(through.rgb, 0.0), 2.2)
                                         : through.rgb;
        const float4 between = float4(seen * through.a, through.a);
        mixed = progress < 0.5 ? lerp(from, between, progress * 2.0)
                               : lerp(between, to, progress * 2.0 - 1.0);
    }
    else if (kind == kWipe || kind == kIris || kind == kDissolve ||
             kind == kPattern)
    {
        turn = colorSpaces.w != 0 ? 1.0 - turn : turn;
        const float soft = max(max(params.z, pixel), 1e-4);
        mixed = lerp(from, to,
                     saturate((progress * (1.0 + soft) - turn) / soft));
    }
    else
        mixed = lerp(from, to, progress);
    return toTarget(mixed) * params.y;
}
