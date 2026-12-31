// Puts a picture of layers over what is under it (PhPictureMix::draw), each of
// its texels where it is. A texture may hold only a part of it all. All are
// premultiplied and in the terms of the target.
// PH_PICTURE_BLEND: worked out with what is under it, and written in its place.
#include "blend2d.hlsli"
#include "dither.hlsli"

Texture2D picture : register(t0, space2);
SamplerState pictureSampler : register(s0, space2);
Texture2D matte : register(t1, space2);
SamplerState matteSampler : register(s1, space2);
#ifdef PH_PICTURE_BLEND
Texture2D under : register(t2, space2);
SamplerState underSampler : register(s2, space2);
#endif

cbuffer MixBlock : register(b0, space3)
{
    int4 how;     // PhPictureMix::Matte, PhVectorCanvas2d::Blend, z: 1 when all
                  // of them hold linear light, 2 when they hold a signal finer
                  // than 8 bits (phTargetTerms), w: how many wipes there are
    float4 share; // x: opacity, y: how many shines there are,
                  // z: PhPictureMix::Paint, w: 1 for what is under it to be
                  // multiplied by, and not its colour
    // Of each wipe (PhPictureMix::Wipe) four: x and y from its middle by a
    // pixel's, with its progress and its softness behind them; its direction,
    // as long as makes one of its way, the same of a circle's radius, how many
    // bands there are; its kind, and 1 when it is reversed and when it leaves.
    float4 wipes[16];
    // Of each shine (PhPictureMix::Shine) four: the first two as a wipe's, with
    // how far along its way its middle is and half of how wide it is behind
    // them; its direction as a wipe's, how soft it is, and how much darker it is
    // beside it; its colour, a signal.
    float4 shines[16];
    int4 places; // from a pixel of the target to the texel of the picture (xy)
                 // and of the matte (zw)
    float4 at;   // xy: of the target's first pixel, in what wipes and shines
                 // are measured in; zw: where the picture is a small one of the
                 // light all over (PhBloom::Glow), one of these pixels in its uv
    int4 without; // left, top, right, bottom: where that is not to be seen
};

static const int kMiddle = 1;
static const int kIris = 2;
static const int kClock = 3;
static const float kTurn = 6.28318531;

float4 texelOf(Texture2D from, int2 at)
{
    uint2 size;
    from.GetDimensions(size.x, size.y);
    return all(at >= 0) && all(at < (int2)size) ? from.Load(int3(at, 0)) : 0.0;
}

// Between the texels of a small picture, without a trace of where they are: a
// cubic B-spline, by four looks between two of them each way.
float4 lightAt(float2 uv)
{
    float2 size;
    picture.GetDimensions(size.x, size.y);
    const float2 place = uv * size - 0.5;
    const float2 f = frac(place), first = place - f + 0.5, g = 1.0 - f;
    const float2 before = g * g * g / 6.0;
    const float2 low = before + (4.0 - 6.0 * f * f + 3.0 * f * f * f) / 6.0;
    const float2 after = f * f * f / 6.0;
    const float2 a = (first - before / low) / size;
    const float2 b = (first + 1.0 + after / (1.0 - low)) / size;
    return lerp(
        lerp(picture.SampleLevel(pictureSampler, b, 0.0),
             picture.SampleLevel(pictureSampler, float2(a.x, b.y), 0.0), low.x),
        lerp(picture.SampleLevel(pictureSampler, float2(b.x, a.y), 0.0),
             picture.SampleLevel(pictureSampler, a, 0.0), low.x),
        low.y);
}

float3 straight(float4 color)
{
    return color.a > 0.0 ? color.rgb / min(color.a, 1.0) : color.rgb;
}

float shareLeft(float4 by)
{
    float light = saturate(dot(heldToSignal(straight(by), how.z == 1), float3(0.2126, 0.7152, 0.0722)))
                  * saturate(by.a);
    switch (how.x)
    {
    case 1: return saturate(by.a);
    case 2: return 1.0 - saturate(by.a);
    case 3: return light;
    case 4: return 1.0 - light;
    default: return 1.0;
    }
}

// How much of a place is there, whose turn comes at `turn` of the way.
float passed(float turn, float progress, float soft)
{
    return saturate((progress * (1.0 + soft) - turn) / soft);
}

float wiped(int index, float2 pixel)
{
    const float4 toX = wipes[index * 4], toY = wipes[index * 4 + 1];
    const float4 way = wipes[index * 4 + 2], as = wipes[index * 4 + 3];
    const int kind = (int)as.x;
    const float2 at = float2(dot(toX.xyz, float3(pixel, 1.0)),
                             dot(toY.xyz, float3(pixel, 1.0)));
    // When its turn comes, 0 to 1, and which way that goes how fast.
    float turn;
    float2 grows;
    if (kind == kIris)
    {
        const float away = length(at);
        turn = away * way.z;
        grows = at / max(away, 1e-6) * way.z;
    }
    else if (kind == kClock)
    {
        const float2 hand = float2(dot(at, way.xy), at.x * way.y - at.y * way.x);
        turn = frac(any(at != 0.0) ? atan2(hand.y, hand.x) / kTurn : 0.0);
        grows = float2(at.y, -at.x) / (max(dot(at, at), 1e-6) * kTurn);
    }
    else
    {
        turn = dot(at, way.xy);
        grows = way.xy;
        if (kind == kMiddle)
        {
            turn = abs(turn) * 2.0;
            grows *= 2.0;
        }
        else
            turn += 0.5;
    }
    if (as.y > 0.5)
        turn = 1.0 - turn;
    const float bands = way.w;
    const float wide =
        clamp(length(grows.x * toX.xy + grows.y * toY.xy) * bands, 1e-5, 1.0);
    turn *= bands;
    // Round about, the last one goes on with the first.
    const bool isRound = kind == kClock;
    const float band =
        isRound ? floor(turn) : clamp(floor(turn), 0.0, bands - 1.0);
    turn -= band;
    const float soft = max(toY.w, wide);
    float share = passed(turn, toX.w, soft);
    // Where a band meets the next one a pixel is of both.
    const float past = turn < 0.5 ? turn : turn - 1.0;
    if (abs(past) < 0.5 * wide &&
        (isRound || (turn < 0.5 ? band > 0.0 : band < bands - 1.0)))
        share = lerp(passed(1.0, toX.w, soft), passed(0.0, toX.w, soft),
                     past / wide + 0.5);
    return as.z > 0.5 ? 1.0 - share : share;
}

// The colour of a pixel, a signal, with the light of a shine on it.
float3 lit(int index, float2 pixel, float3 signal)
{
    const float4 toX = shines[index * 4], toY = shines[index * 4 + 1];
    const float4 way = shines[index * 4 + 2], light = shines[index * 4 + 3];
    const float2 at = float2(dot(toX.xyz, float3(pixel, 1.0)),
                             dot(toY.xyz, float3(pixel, 1.0)));
    const float away = abs(dot(at, way.xy) + 0.5 - toX.w);
    const float wide = max(length(way.x * toX.xy + way.y * toY.xy), 1e-5);
    const float share = smoothstep(
        0.0, 1.0,
        (toY.w + 0.5 * wide - away) / max(toY.w * way.z, wide));
    return signal * (1.0 - way.w * (1.0 - share)) + light.rgb * share;
}

struct Input
{
    float2 uv : TEXCOORD0;
    float4 position : SV_Position;
};

float4 main(Input input) : SV_Target
{
    const int2 texel = (int2)input.position.xy;
    const float2 pixel = input.position.xy + at.xy;
    float4 color;
    if (at.z > 0.0)
    {
        if (all(pixel >= without.xy) && all(pixel < without.zw))
            discard;
        color = lightAt(pixel * at.zw);
        if (color.a <= 0.0)
            discard;
    }
    else
        color = texelOf(picture, texel + places.xy);
    const int paint = (int)share.z;
    if (paint != 0)
    {
        color.a = saturate(color.a);
        color.rgb = color.a * float3(paint == 2, paint == 3, paint == 4);
    }
    color *= share.x;
    if (how.x != 0)
        color *= shareLeft(texelOf(matte, texel + places.zw));
    for (int i = 0; i < how.w; ++i)
        color *= wiped(i, pixel);
    const int lights = (int)share.y;
    if (lights > 0 && color.a > 0.0)
    {
        float3 signal = heldToSignal(straight(color), how.z == 1);
        for (int j = 0; j < lights; ++j)
            signal = lit(j, pixel, signal);
        // Past white there is only something where it holds light.
        if (how.z != 1)
            signal = saturate(signal);
        color.rgb = signalToHeld(signal, how.z == 1) * min(color.a, 1.0);
    }
#ifdef PH_PICTURE_BLEND
    // What nothing lies on keeps its smooth edges.
    if (color.a <= 0.0 && max(color.r, max(color.g, color.b)) <= 0.0)
        discard;
    float4 below = under.Load(int3(texel, 0));
    float over = saturate(color.a), had = saturate(below.a);
    float3 both = blendedHeld(how.y, straight(color), straight(below),
                              how.z == 1) * (over * had);
    color = float4(color.rgb * (1.0 - had) + below.rgb * (1.0 - over) + both,
                   over + had * (1.0 - over));
    if (how.z == 0)
        color = phFadedTo8(color, input.position.xy);
#else
    // Light, and what is faded, masked, lit or out of focus, has values between
    // the steps of 8 bits. In those here, and what it covers with it: a little less
    // than none would come out as none, and what is under it too bright for that.
    if (how.z == 0)
        color = phFadedTo8(color, input.position.xy);
    if (share.w > 0.5)
        color.rgb += 1.0 - saturate(color.a);
#endif
    return color;
}
