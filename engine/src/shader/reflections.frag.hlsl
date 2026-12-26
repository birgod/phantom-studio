// The steps of PhScreenReflections (see the variants in CMakeLists.txt):
//   PH_SSR_TRACE   what of the picture before each point mirrors
//   PH_SSR_SMOOTH  that spread as wide as the surface is rough
//   PH_SSR_KEEP    a picture and its metres, for the next
// A colour found is times how sure it is, which is in a.
#include "mirrored.hlsli"

#if defined(PH_SSR_KEEP)
Texture2D colorMap : register(t0, space2);
SamplerState colorSmp : register(s0, space2);
Texture2D metresMap : register(t1, space2);
SamplerState metresSmp : register(s1, space2);

float4 main(float2 uv : TEXCOORD0, float4 position : SV_Position) : SV_Target
{
    const int3 here = int3(int2(position.xy), 0);
    return float4(colorMap.Load(here).rgb, min(metresMap.Load(here).r, 60000.0));
}
#else

// What phSeenOf says of each point of the view.
Texture2D seenMap : register(t0, space2);
SamplerState seenSmp : register(s0, space2);
Texture2D metresMap : register(t1, space2);
SamplerState metresSmp : register(s1, space2);
#if defined(PH_SSR_TRACE)
// The picture before, and smaller; a: how far away what it shows was.
Texture2D beforeMap : register(t2, space2);
SamplerState beforeSmp : register(s2, space2);
#else
Texture2D foundMap : register(t2, space2);
SamplerState foundSmp : register(s2, space2);
Texture2D wideMap : register(t3, space2);
SamplerState wideSmp : register(s3, space2);
#endif

// Everything in the world is from the eye.
cbuffer ReflectionBlock : register(b0, space3)
{
    // What is seen at (x, y) in -1..1, by rows:
    //   start * (x, y, 1) + metres * along * (x, y, 1)
    float4 start[3];
    float4 along[3];
    float4 view[3];   // a point to x, y and w of the view
    float4 before[3]; // and of the one before
    float4 ahead;     // xyz: the way metres are along, w: pixels to a metre at
                      // 1 m (or anywhere, without perspective)
    float4 limits;    // x: metres a ray goes, y: how thick things are, z: the
                      // roughest that mirrors, w: whether there is perspective
    int4 sizes;       // xy: the picture, z: levels of beforeMap, w: counts the
                      // pictures that are laid over each other
};

struct Input
{
    float2 uv : TEXCOORD0;
    float4 position : SV_Position;
};

float3 rows(float4 by[3], float3 v)
{
    return float3(dot(by[0].xyz, v), dot(by[1].xyz, v), dot(by[2].xyz, v));
}
float3 placed(float4 by[3], float3 at)
{
    return float3(dot(by[0], float4(at, 1.0)), dot(by[1], float4(at, 1.0)), dot(by[2], float4(at, 1.0)));
}
float2 screenOf(float2 pixel)
{
    return float2(2.0, -2.0) * pixel / float2(sizes.xy) + float2(-1.0, 1.0);
}
float3 pointAt(float2 screen, float metres)
{
    const float3 at = float3(screen, 1.0);
    return rows(start, at) + metres * rows(along, at);
}
// Another for each pixel, evenly spread among neighbours.
float between(float2 pixel)
{
    pixel += 5.588238 * float(sizes.w & 63);
    return frac(52.9829189 * frac(dot(pixel, float2(0.06711056, 0.00583715))));
}

#if defined(PH_SSR_TRACE)
static const int kSteps = 160;
static const int kCloser = 5;

struct Output
{
    float4 found : SV_Target0;
    // x: how wide what is mirrored is spread, in pixels. Metal wants as many
    // as the texture has.
    float2 wide : SV_Target1;
};

int2 pixelOf(float2 screen)
{
    return clamp(int2((screen * float2(0.5, -0.5) + 0.5) * float2(sizes.xy)), 0, sizes.xy - 1);
}
// 0 at the edge of the picture: what is past it is not known.
float inside(float2 screen)
{
    const float2 left = saturate((1.0 - abs(screen)) / 0.12);
    return left.x * left.y;
}

// Whether a ray so deep in the picture has met what stands there. `last` is how
// deep it was when it was last seen: what it met while behind something else is
// taken to go on there as it does beside it. What stands well before that is
// what it goes by behind.
bool meets(float deep, float last, float stands)
{
    return stands > 0.0 && deep > stands * 1.0005 && stands + limits.y > min(deep, last);
}

Output main(Input input)
{
    Output output;
    output.found = 0.0;
    output.wide = 0.0;
    const int2 here = int2(input.position.xy);
    const float4 seen = seenMap.Load(int3(here, 0));
    const float metres = metresMap.Load(int3(here, 0)).r;
    if (!phIsSeen(seen) || metres <= 0.0)
        return output;
    const float roughness = phSeenRoughness(seen);
    float sure = 1.0 - smoothstep(0.7, 1.0, roughness / limits.z);
    if (sure <= 0.0)
        return output;

    const float3 N = phSeenNormal(seen);
    const float2 screen = screenOf(input.position.xy);
    const float3 at = pointAt(screen, metres);
    const float3 R = reflect(normalize(rows(along, float3(screen, 1.0))), N);

    // As far as it may go, but not past the eye.
    float reach = limits.x;
    const float nearer = -dot(ahead.xyz, R);
    if (limits.w > 0.5 && nearer > 0.0)
        reach = min(reach, 0.95 * metres / nearer);
    const float3 first = placed(view, at);
    const float3 last = placed(view, at + R * reach);
    // These go evenly along a line in the picture.
    const float4 from = float4(first.xy, metres, 1.0) / first.z;
    const float4 to = float4(last.xy, dot(ahead.xyz, at + R * reach), 1.0) / last.z;
    const float2 way = to.xy - from.xy;
    const float2 edges = (1.0 - sign(way) * from.xy) / max(abs(way), 1e-6);
    const float share = saturate(min(edges.x, edges.y));
    const float2 pixels = abs(way) * share * 0.5 * float2(sizes.xy);
    const float many = max(pixels.x, pixels.y);
    if (many < 1.5)
        return output;
    const int steps = min((int)ceil(many), kSteps);

    const float moved = many > kSteps ? between(input.position.xy) : 0.5;
    float past = 1.0 / many * share; // still at the point itself
    float shown = lerp(from, to, past).z / lerp(from, to, past).w; // meets' last
    float pastStands = metres;
    float hit = -1.0;
    [loop]
    for (int i = 0; i < steps; ++i)
    {
        const float now = (float(i) + moved + 0.5) / steps * share;
        if (now <= past)
            continue;
        const float4 there = lerp(from, to, now);
        const float deep = there.z / there.w;
        const float stands = metresMap.Load(int3(pixelOf(there.xy), 0)).r;
        if (meets(deep, shown, stands))
        {
            hit = now;
            break;
        }
        if (stands <= 0.0 && pastStands > 0.0)
        {
            // It may have met something just before that ended.
            float ends = now;
            [unroll]
            for (int j = 0; j < 3 && hit < 0.0; ++j)
            {
                const float middle = 0.5 * (past + ends);
                const float4 mid = lerp(from, to, middle);
                const float standsThere = metresMap.Load(int3(pixelOf(mid.xy), 0)).r;
                if (meets(mid.z / mid.w, shown, standsThere))
                    hit = middle;
                else if (standsThere > 0.0)
                    past = middle;
                else
                    ends = middle;
            }
            if (hit >= 0.0)
                break;
        }
        past = now;
        pastStands = stands;
        if (stands <= 0.0 || deep <= stands * 1.0005)
            shown = deep;
    }
    if (hit < 0.0)
        return output;
    [unroll]
    for (int k = 0; k < kCloser; ++k)
    {
        const float middle = 0.5 * (past + hit);
        const float4 there = lerp(from, to, middle);
        const float stands = metresMap.Load(int3(pixelOf(there.xy), 0)).r;
        if (meets(there.z / there.w, shown, stands))
            hit = middle;
        else
            past = middle;
    }

    const float4 end = lerp(from, to, hit);
    const int2 spot = pixelOf(end.xy);
    const float stands = metresMap.Load(int3(spot, 0)).r;
    if (stands <= 0.0)
        return output;
    // The far side of what is seen is not seen.
    const float4 other = seenMap.Load(int3(spot, 0));
    if (phIsSeen(other) && dot(phSeenNormal(other), R) > 0.1)
        return output;
    const float gone = length(pointAt(end.xy, stands) - at);
    const float wide = roughness * roughness * gone * ahead.w / (limits.w > 0.5 ? stands : 1.0);

    // Something else may have been there in the picture before, or beside it in
    // the smaller ones where it came out from behind that. Then the same thing
    // a little further on or back.
    const bool cameOut = end.z / end.w > stands + limits.y;
    const float apart = max(8.0, min(1.5 * wide, 60.0));
    static const float kBeside[6] = {0.0, 1.0, 2.0, 4.0, -1.0, -2.0};
    float2 wasAt = 0.0;
    bool isKnown = false;
    [loop]
    for (int j = cameOut ? 1 : 0; j < 6 && !isKnown; ++j)
    {
        const float4 beside = lerp(from, to, clamp(hit + kBeside[j] * apart * share / many, 0.0, share));
        const float there = metresMap.Load(int3(pixelOf(beside.xy), 0)).r;
        if (there <= 0.0 || abs(there - stands) > 0.05 * stands)
            continue;
        const float3 was = placed(before, pointAt(beside.xy, there));
        if (was.z <= 0.0)
            continue;
        wasAt = was.xy / was.z;
        isKnown = limits.w < 0.5 ||
                  abs(beforeMap.Load(int3(pixelOf(wasAt), 0)).a - was.z) < 0.03 * was.z;
    }
    if (!isKnown)
    {
        const float3 was = placed(before, pointAt(end.xy, stands));
        if (was.z <= 0.0)
            return output;
        wasAt = was.xy / was.z;
    }
    sure *= inside(end.xy) * inside(wasAt) * (1.0 - smoothstep(0.8, 1.0, gone / limits.x));
    if (sure <= 0.0)
        return output;

    // The other half of the spread is smoothing's.
    const float level = clamp(log2(max(0.5 * wide, 1.0)), 0.0, float(sizes.z - 1));
    const float3 color = max(beforeMap.SampleLevel(beforeSmp, wasAt * float2(0.5, -0.5) + 0.5, level).rgb, 0.0);
    output.found = float4(min(color, 60000.0) * sure, sure);
    output.wide = wide;
    return output;
}

#elif defined(PH_SSR_SMOOTH)
static const int kTaps = 16;
static const float kWidest = 24.0;

float4 main(Input input) : SV_Target
{
    const int2 here = int2(input.position.xy);
    const float4 own = foundMap.Load(int3(here, 0));
    const float4 seen = seenMap.Load(int3(here, 0));
    if (!phIsSeen(seen) || phSeenRoughness(seen) >= limits.z)
        return 0.0;
    const float metres = metresMap.Load(int3(here, 0)).r;
    const float3 N = phSeenNormal(seen);
    const float turned = between(input.position.xy) * 6.2831853;

    // What finds nothing goes by what is found round it.
    float wide = wideMap.Load(int3(here, 0)).r;
    [unroll]
    for (int i = 0; i < 4; ++i)
    {
        const float angle = turned + i * 1.5707963;
        const int2 there = here + int2(round(float2(cos(angle), sin(angle)) * kWidest * 0.25 * (i + 1) * saturate(4.0 * phSeenRoughness(seen))));
        wide = max(wide, wideMap.Load(int3(clamp(there, 0, sizes.xy - 1), 0)).r);
    }
    wide = min(wide, kWidest);
    if (wide < 1.0)
        return own;

    float4 sum = own;
    float weight = 1.0;
    [unroll]
    for (int k = 0; k < kTaps; ++k)
    {
        const float angle = turned + k * 2.3999632;
        const float2 off = float2(cos(angle), sin(angle)) * sqrt((k + 0.5) / kTaps) * wide;
        const int2 there = here + int2(round(off));
        if (any(there < 0) || any(there >= sizes.xy))
            continue;
        const float4 other = seenMap.Load(int3(there, 0));
        const float far = metresMap.Load(int3(there, 0)).r;
        // Of the same surface: in its plane, and facing the same way.
        if (!phIsSeen(other) || dot(phSeenNormal(other), N) < 0.95 || far <= 0.0)
            continue;
        const float3 beside = pointAt(screenOf(float2(there) + 0.5), far) -
                              pointAt(screenOf(input.position.xy), metres);
        if (abs(dot(beside, N)) > 0.02 * metres)
            continue;
        sum += foundMap.Load(int3(there, 0));
        weight += 1.0;
    }
    return sum / weight;
}
#endif
#endif // PH_SSR_KEEP
