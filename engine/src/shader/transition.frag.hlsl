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
                       // in pixels
    float4 through;    // the colour of a Dip, as seen on screen; of Tiles, x:
                       // how many there are down the picture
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
static const int kTiles = 9;
static const int kZoom = 10;
static const int kSpin = 11;
static const int kShrink = 12;
static const int kHue = 13;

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

// From 0 to 1 the way the angle says, of a place in heights from the middle.
float turnAlong(float2 place)
{
    float2 to = float2(way.x, -way.y);
    float reach = abs(to.x) * way.z + abs(to.y);
    return dot(place, to) / reach + 0.5;
}

// Which of its colours one is: red 0, green 0.33, blue 0.67, and grey 1.
float hueOf(float4 color)
{
    const float3 c = color.rgb;
    const float most = max(c.r, max(c.g, c.b));
    const float range = most - min(c.r, min(c.g, c.b));
    if (range <= most * 0.1 || range <= 1e-4)
        return 1.0;
    const float hue = most == c.r   ? (c.g - c.b) / range
                      : most == c.g ? (c.b - c.r) / range + 2.0
                                    : (c.r - c.g) / range + 4.0;
    return hue / 6.0 - floor(hue / 6.0);
}

// The picture so many times as large, and turned, about its middle; past its
// edge it goes on mirrored, so that there is none to be seen.
float2 grown(float2 uv, float size, float turn)
{
    float2 at = (uv - 0.5) * float2(way.z, 1.0) / size;
    float s, c;
    sincos(turn, s, c);
    at = float2(at.x * c - at.y * s, at.x * s + at.y * c);
    at = at / float2(way.z, 1.0) + 0.5;
    return 1.0 - abs(1.0 - (at - 2.0 * floor(at * 0.5)));
}

// When a place changes: 0 is first and 1 last. uv goes down, the angle up.
float turnOf(float2 uv, int kind)
{
    float2 place = (uv - 0.5) * float2(way.z, 1.0);
    if (kind == kWipe)
    {
        return turnAlong(place);
    }
    if (kind == kIris)
        return length(place) / (0.5 * length(float2(way.z, 1.0)));
    if (kind == kDissolve)
        return hashOf((int2)floor(uv * float2(way.z, 1.0) * way.w /
                                  params.w));
    if (kind == kTiles)
    {
        const float2 squares = max(round(float2(way.z, 1.0) * through.x), 1.0);
        const float2 inside = abs(frac(uv * squares) - 0.5) * 2.0;
        const float2 middle = (floor(uv * squares) + 0.5) / squares;
        const float order = turnAlong((middle - 0.5) * float2(way.z, 1.0));
        return lerp(order, max(inside.x, inside.y), 0.35);
    }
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
    float2 toUv = moves ? uv + along * (1.0 - progress) : uv;
    float2 fromUv = kind == kPush ? uv - along * progress : uv;
    const bool reversed = colorSpaces.w != 0;
    if (kind == kZoom || kind == kSpin)
    {
        // As fast at any size: a zoom is even when each moment is so many times
        // the last.
        const float half = reversed ? -1.0 : 1.0;
        const float turn = kind == kSpin ? 3.14159265 * half : 0.0;
        const float size = kind == kSpin ? 1.0 : half * 2.0;
        fromUv = grown(uv, exp2(progress * size), progress * turn);
        toUv = grown(uv, exp2((progress - 1.0) * size),
                     (progress - 1.0) * turn);
    }
    else if (kind == kShrink)
    {
        const float size = max(reversed ? progress : 1.0 - progress, 1e-4);
        const float2 small = (uv - 0.5) / size + 0.5;
        if (reversed)
            toUv = small;
        else
            fromUv = small;
    }
    const float4 from = fromMap.Sample(fromSmp, fromUv);
    const float4 to = toMap.Sample(toSmp, toUv);
    float turn = kind == kHue ? hueOf(from) : turnOf(uv, kind);
    const float pixel =
        kind == kWipe || kind == kIris ? fwidth(turn) : 0.0;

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
             kind == kPattern || kind == kTiles || kind == kHue)
    {
        turn = reversed ? 1.0 - turn : turn;
        const float soft = max(max(params.z, pixel), 1e-4);
        mixed = lerp(from, to,
                     saturate((progress * (1.0 + soft) - turn) / soft));
    }
    else if (kind == kZoom || kind == kSpin)
        // Between the two only halfway, or one sees both at once.
        mixed = lerp(from, to, smoothstep(0.25, 0.75, progress));
    else if (kind == kShrink)
    {
        const float4 over = reversed ? to : from;
        const float4 under = reversed ? from : to;
        const float2 at = reversed ? toUv : fromUv;
        const float size = max(reversed ? progress : 1.0 - progress, 1e-4);
        // A pixel wide, as the picture is on screen.
        const float2 edge = (0.5 - abs(at - 0.5)) * size *
                            float2(way.z, 1.0) * way.w;
        const float shown = size <= 1e-4 ? 0.0
                            : size >= 1.0
                                ? 1.0
                                : saturate(min(edge.x, edge.y) + 0.5);
        mixed = lerp(under, over, shown);
    }
    else
        mixed = lerp(from, to, progress);
    return toTarget(mixed) * params.y;
}
