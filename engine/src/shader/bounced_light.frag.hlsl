// The steps of PhBouncedLight (see the variants in CMakeLists.txt), all but the
// last at half the picture's size:
//   PH_BOUNCE_HALF    every other point of what is seen
//   PH_BOUNCE_TRACE   the light that comes to each point from what is seen
//   PH_BOUNCE_BLEND   that over what the pictures before came to
//   PH_BOUNCE_SMOOTH  and over what is beside it on the same surface
//   PH_BOUNCE_WHOLE   for every pixel of the picture
// In a is how much of what is above the point it comes from, each way weighted
// as a surface takes it; the light is times that.
//
// Along a line through the point, another in every pixel and picture, what
// stands there covers a part of the half circle above it, from where it begins
// to how far back it is taken to go:
// "Screen Space Indirect Lighting with Visibility Bitmask", Therrien et al.
// 2023. What is nearer hides what is behind, so each part is lit by one thing.
#include "mirrored.hlsli"

// Of the picture for HALF and WHOLE, half as large for the others: they look
// all over it, which is many times slower the larger it is.
Texture2D seenMap : register(t0, space2); // phSeenOf
SamplerState seenSmp : register(s0, space2);
Texture2D metresMap : register(t1, space2);
SamplerState metresSmp : register(s1, space2);
#if !defined(PH_BOUNCE_HALF)
// TRACE: the picture before, and smaller; a: how far away what it shows was.
// The others: what the step before came to.
Texture2D lightMap : register(t2, space2);
SamplerState lightSmp : register(s2, space2);
#endif
#if defined(PH_BOUNCE_BLEND)
Texture2D keptMap : register(t3, space2);
SamplerState keptSmp : register(s3, space2);
Texture2D keptInfoMap : register(t4, space2); // x: metres, y: how many it is of
SamplerState keptInfoSmp : register(s4, space2);
#elif defined(PH_BOUNCE_SMOOTH)
Texture2D infoMap : register(t3, space2);
SamplerState infoSmp : register(s3, space2);
#endif

// Everything in the world is from the eye.
cbuffer BounceBlock : register(b0, space3)
{
    // What is seen at (x, y) in -1..1, by rows:
    //   start * (x, y, 1) + metres * along * (x, y, 1)
    float4 start[3];
    float4 along[3];
    float4 before[3]; // a point to x, y and w of the view before
    float4 limits;    // x: metres light goes, y: how thick things are, z: how
                      // much of it there is, w: whether there is perspective
    float4 scales;    // x: pixels to a metre at 1 m (or anywhere, without
                      // perspective), y: levels of the picture before, z: counts
                      // the pictures, w: 1 when there are kept ones
    int4 sizes;       // xy: the picture, zw: half of it
};

struct Input
{
    float2 uv : TEXCOORD0;
    float4 position : SV_Position;
};

static const float kPi = 3.14159265359;

float3 rows(float4 by[3], float3 v)
{
    return float3(dot(by[0].xyz, v), dot(by[1].xyz, v), dot(by[2].xyz, v));
}
float3 placed(float4 by[3], float3 at)
{
    return float3(dot(by[0], float4(at, 1.0)), dot(by[1], float4(at, 1.0)), dot(by[2], float4(at, 1.0)));
}
float3 screenOf(float2 pixel)
{
    return float3(float2(2.0, -2.0) * pixel / float2(sizes.xy) + float2(-1.0, 1.0), 1.0);
}
float3 pointAt(float3 screen, float metres)
{
    return rows(start, screen) + metres * rows(along, screen);
}
// The pixel of the picture that one of half its size stands for.
int2 wholeOf(int2 halved) { return min(halved * 2, sizes.xy - 1); }
float metresAt(int2 pixel) { return metresMap.Load(int3(pixel, 0)).r; }

// Another for each pixel, evenly spread among neighbours, and for each picture.
float between(float2 pixel)
{
    pixel += 5.588238 * fmod(scales.z, 64.0);
    return frac(52.9829189 * frac(dot(pixel, float2(0.06711056, 0.00583715))));
}

// Where in the picture one of half its size is.
float3 screenOfHalf(int2 halved) { return screenOf(float2(wholeOf(halved)) + 0.5); }

#if defined(PH_BOUNCE_HALF)
struct Output
{
    float4 seen : SV_Target0;
    float metres : SV_Target1;
};

Output main(Input input)
{
    Output output;
    const int2 here = wholeOf(int2(input.position.xy));
    output.seen = seenMap.Load(int3(here, 0));
    output.metres = metresAt(here);
    return output;
}

#elif defined(PH_BOUNCE_TRACE)
static const int kLines = 1;
static const int kSteps = 24;
static const float kParts = 32.0;

// How much light a surface leaning by `tilt` takes from between the line of
// sight and `angle` to one side of it.
float taken(float angle, float tilt)
{
    return 0.25 * (cos(tilt) + 2.0 * angle * sin(tilt) - cos(2.0 * angle - tilt));
}
uint firstBits(int many)
{
    return many >= 32 ? 0xffffffffu : (1u << uint(max(many, 0))) - 1u;
}

// How many pixels off the `k`th thing to look at is: closer together near the
// point, where more of what it sees is.
float gapOf(float k, float pixels)
{
    const float share = max(k, 0.0) / kSteps;
    return max(share * share * pixels, max(k, 0.0) + 0.5);
}
// What grows evenly from one pixel of a plane to the next, and back again.
float evenly(float metres) { return limits.w > 0.5 ? 1.0 / metres : metres; }
// Of a line from `at` to `to`, along and above a surface, where it goes below.
float2 cutOff(float2 at, float2 to)
{
    if (at.y >= 0.0 || to.y <= 0.0)
        return at;
    return float2(lerp(to.x, at.x, to.y / max(to.y - at.y, 1e-9)), 0.0);
}
// How much of the light there is comes from one side of what is there, along
// and above the surface.
float shareTo(float2 there, float cosine, float sine, float tilt, float low, float whole)
{
    // Straight beside the line it is on no side of it.
    there.x += abs(there.x) < 1e-6 ? 1e-5 : 0.0;
    const float angle = clamp(atan2(dot(there, float2(cosine, sine)), dot(there, float2(-sine, cosine))),
                              tilt - 0.5 * kPi, tilt + 0.5 * kPi);
    const float some = taken(angle, tilt);
    return (angle < 0.0 ? low - some : low + some) / whole;
}

float4 main(Input input) : SV_Target
{
    const int2 here = int2(input.position.xy);
    const float4 seen = seenMap.Load(int3(here, 0));
    const float metres = metresAt(here);
    if (!phIsSeen(seen) || metres <= 0.0)
        return 0.0;
    const float3 screen = screenOfHalf(here);
    const float3 at = pointAt(screen, metres);
    const float3 V = -normalize(rows(along, screen));
    const float3 N = phSeenNormal(seen);
    // Of the half picture.
    const float pixels = min(0.5 * limits.x * scales.x / (limits.w > 0.5 ? metres : 1.0),
                             float(max(sizes.z, sizes.w)));
    if (pixels < 1.0)
        return 0.0;
    const float turned = between(input.position.xy);
    const float moved = between(input.position.yx + 37.0);
    const float part = frac(turned * 7.0 + moved);

    float4 sum = 0.0;
    [unroll]
    for (int i = 0; i < kLines; ++i)
    {
        const float turn = (i + turned) * kPi / kLines;
        const float2 way = float2(cos(turn), sin(turn));
        // The same way in the world, square to the line of sight.
        const float3 screenWay = float3(way.x, -way.y * sizes.x / sizes.y, 0.0);
        float3 side = rows(start, screenWay) + metres * rows(along, screenWay);
        side = normalize(side - V * dot(side, V));
        const float3 axis = cross(side, V);
        const float3 within = N - axis * dot(N, axis);
        const float amount = length(within);
        const float cosine = dot(within, V) / max(amount, 1e-6);
        const float sine = dot(within, side) / max(amount, 1e-6);
        // Faces away, which only its pixel's own normal does.
        if (amount < 1e-3 || cosine <= 0.01)
            continue;
        const float tilt = (sine < 0.0 ? -1.0 : 1.0) * acos(min(cosine, 1.0));
        const float3 surface = side * cosine - V * sine;
        const float low = taken(tilt - 0.5 * kPi, tilt);
        const float whole = low + taken(tilt + 0.5 * kPi, tilt);

        uint covered = 0u;
        float4 found = 0.0;
        float3 last = 0.0; // what was met last on this side
        float2 overLast = 0.0;
        float farLast = 0.0;
        float gapLast = 0.0;
        [loop]
        for (int n = 0; n < kSteps * 2; ++n)
        {
            const bool isFirst = n % kSteps == 0;
            const float k = float(n % kSteps) + moved;
            const float2 outwards = n < kSteps ? way : -way;
            const float gap = gapOf(k, pixels);
            const int2 there = int2(floor(float2(here) + 0.5 + outwards * gap));
            const bool isInside = all(there >= 0) && all(there < sizes.zw);
            const float far = isInside ? metresAt(there) : 0.0;
            const float3 screenThere = screenOfHalf(there);
            const float3 stands = pointAt(screenThere, far);
            const float3 to = stands - at;
            const float gone = length(to);
            if (far <= 0.0 || gone >= limits.x || gone <= 1e-5)
            {
                farLast = 0.0;
                continue;
            }
            const float3 sight = normalize(rows(along, screenThere));
            // How far along the surface and how high above it.
            const float2 over = float2(dot(to, surface), dot(to, N) / amount);

            // From where it covers. What it has in common with the one before
            // is all between them; else it is flat before the eye, and begins
            // half way to that.
            const float apart = dot(float2(there - here), outwards);
            float2 since;
            float growing = 0.0; // evenly across a plane, from pixel to pixel
            if (isFirst)
                since = float2(over.x, 0.0);
            else
            {
                const float3 step = to - last;
                const float deep = dot(step, sight);
                if (farLast > 0.0 && abs(deep) < 4.0 * length(step - sight * deep) + 0.02 * far)
                {
                    since = overLast;
                    if (apart > gapLast + 1.5)
                        growing = (evenly(far) - evenly(farLast)) / (apart - gapLast);
                }
                else
                {
                    const float2 middle = float2(here) + 0.5 + outwards * 0.5 * (gap + gapOf(k - 1.0, pixels));
                    const float3 flat = pointAt(screenOf(2.0 * middle), far) - at;
                    since = float2(dot(flat, surface), dot(flat, N) / amount);
                }
            }
            last = to;
            overLast = over;
            farLast = far;
            gapLast = apart;
            // It goes on like that half way to the next.
            const float onwards = 0.5 * max(gapOf(k + 1.0, pixels) - gap - 1.0, 0.0);
            const float next = clamp(evenly(far) + growing * onwards, evenly(far) / 1.5, evenly(far) * 1.5);
            const float3 past = pointAt(screenOf(2.0 * (float2(there) + outwards * onwards) + 0.5), evenly(next)) - at;
            const float2 goesOn = float2(dot(past, surface), dot(past, N) / amount);
            if (max(over.y, max(since.y, goesOn.y)) <= 0.0)
                continue;

            // And as far back as it goes. As shares of all the light there is;
            // below the surface it covers nothing, wherever it goes on to.
            const float2 on = float2(dot(sight, surface), dot(sight, N) / amount) * limits.y;
            float2 ends = float2(1.0, 0.0);
            [unroll]
            for (int e = 0; e < 4; ++e)
            {
                const float2 front = e == 0 ? cutOff(over, since)
                                   : e == 1 ? cutOff(since, over)
                                   : e == 2 ? cutOff(over, goesOn) : cutOff(goesOn, over);
                if (front.y < 0.0)
                    continue;
                const float a = shareTo(front, cosine, sine, tilt, low, whole);
                const float b = shareTo(cutOff(front + on, front), cosine, sine, tilt, low, whole);
                ends = float2(min(ends.x, min(a, b)), max(ends.y, max(a, b)));
            }
            const int from = int(floor(saturate(ends.x) * kParts + part));
            const int until = int(floor(saturate(ends.y) * kParts + part));
            const uint fresh = firstBits(until) & ~firstBits(from) & ~covered;
            if (fresh == 0u)
                continue;
            covered |= fresh;
            // Of what is seen from behind it is not known how bright its other
            // side is. What says nothing of how it faces glows all round.
            const float4 other = seenMap.Load(int3(there, 0));
            if (phIsSeen(other) && dot(phSeenNormal(other), to) >= 0.0)
                continue;
            const float3 was = placed(before, stands);
            if (was.z <= 0.0)
                continue;
            const float2 wasAt = was.xy / was.z * float2(0.5, -0.5) + 0.5;
            if (any(wasAt < 0.0) || any(wasAt >= 1.0))
                continue;
            if (limits.w > 0.5 &&
                abs(lightMap.Load(int3(int2(wasAt * float2(sizes.xy)), 0)).a - was.z) > 0.05 * was.z)
                continue;
            const float level = clamp(log2(max(gap - gapOf(k - 1.0, pixels), 1.0)), 0.0, min(scales.y - 1.0, 4.0));
            const float3 color = clamp(lightMap.SampleLevel(lightSmp, wasAt, level).rgb, 0.0, 60000.0);
            // It fades out before it ends.
            const float many = countbits(fresh) * saturate((1.0 - gone / limits.x) * 4.0);
            found += float4(color, 1.0) * many;
        }
        sum += found * (amount * whole / kParts);
    }
    sum /= kLines;
    // One pixel that is no number would be all of them some pictures on.
    if (any(isnan(sum)) || any(isinf(sum)))
        return 0.0;
    // It may come out a little over the whole.
    return sum.a > 1.0 ? sum / sum.a : sum;
}

#elif defined(PH_BOUNCE_BLEND)
struct Output
{
    float4 light : SV_Target0;
    float2 info : SV_Target1;
};

static const float kMost = 24.0;

Output main(Input input)
{
    Output output;
    output.light = 0.0;
    output.info = 0.0;
    const int2 halved = int2(input.position.xy);
    const float metres = metresAt(halved);
    if (metres <= 0.0 || !phIsSeen(seenMap.Load(int3(halved, 0))))
        return output;
    const float4 now = lightMap.Load(int3(halved, 0));
    output.light = now;
    output.info = float2(metres, 1.0);
    if (scales.w < 0.5)
        return output;

    const float3 was = placed(before, pointAt(screenOfHalf(halved), metres));
    if (was.z <= 0.0)
        return output;
    const float2 spot = ((was.xy / was.z * float2(0.5, -0.5) + 0.5) * float2(sizes.xy) - 0.5) * 0.5;
    const int2 corner = int2(floor(spot));
    const float2 part = spot - float2(corner);
    // How far away it was, by its own measure: of w when there is perspective.
    const float expected = limits.w > 0.5 ? was.z : metres;
    float4 kept = 0.0;
    float count = 0.0, total = 0.0;
    [unroll]
    for (int i = 0; i < 4; ++i)
    {
        const int2 step = int2(i & 1, i >> 1);
        const int2 there = corner + step;
        if (any(there < 0) || any(there >= sizes.zw))
            continue;
        const float2 info = keptInfoMap.Load(int3(there, 0)).rg;
        if (info.y <= 0.0 || abs(info.x - expected) > 0.04 * expected)
            continue;
        const float2 share = lerp(1.0 - part, part, float2(step));
        const float weight = share.x * share.y + 1e-4;
        kept += keptMap.Load(int3(there, 0)) * weight;
        count += info.y * weight;
        total += weight;
    }
    if (total < 0.01)
        return output;
    kept /= total;
    count /= total;

    // What does not go with what is found round it now is of another light, or
    // of something that has moved on.
    float4 mean = 0.0, square = 0.0;
    float many = 0.0;
    [unroll]
    for (int y = -2; y <= 2; ++y)
        [unroll]
        for (int x = -2; x <= 2; ++x)
        {
            const int2 there = halved + int2(x, y);
            if (any(there < 0) || any(there >= sizes.zw) ||
                abs(metresAt(there) - metres) > 0.1 * metres)
                continue;
            const float4 other = lightMap.Load(int3(there, 0));
            mean += other;
            square += other * other;
            many += 1.0;
        }
    mean /= many;
    const float4 spread = sqrt(max(square / many - mean * mean, 0.0)) * 1.25 + 0.02 * mean;
    kept = clamp(kept, mean - spread, mean + spread);
    count = min(count + 1.0, kMost);
    output.light = lerp(kept, now, 1.0 / count);
    output.info.y = count;
    return output;
}

#elif defined(PH_BOUNCE_SMOOTH)
static const int kTaps = 24;

float4 main(Input input) : SV_Target
{
    const int2 halved = int2(input.position.xy);
    const float4 own = lightMap.Load(int3(halved, 0));
    const float count = infoMap.Load(int3(halved, 0)).g;
    if (count <= 0.0)
        return own;
    const float metres = metresAt(halved);
    const float3 N = phSeenNormal(seenMap.Load(int3(halved, 0)));
    const float3 at = pointAt(screenOfHalf(halved), metres);
    // Wider where there is little to go by yet.
    const float wide = lerp(20.0, 9.0, saturate(count / 12.0)) * max(float(sizes.w) / 540.0, 0.35);
    const float turned = between(input.position.xy) * 6.2831853;
    float4 sum = own;
    float weight = 1.0;
    [unroll]
    for (int k = 0; k < kTaps; ++k)
    {
        const float angle = turned + k * 2.3999632;
        const float2 off = float2(cos(angle), sin(angle)) * sqrt((k + 0.5) / kTaps) * wide;
        const int2 there = halved + int2(round(off));
        if (any(there < 0) || any(there >= sizes.zw))
            continue;
        const float4 other = seenMap.Load(int3(there, 0));
        const float far = metresAt(there);
        if (!phIsSeen(other) || far <= 0.0)
            continue;
        // Of the same surface: near its plane, and facing much the same way.
        const float3 beside = pointAt(screenOfHalf(there), far) - at;
        const float same = pow(saturate(dot(phSeenNormal(other), N)), 16.0) *
                           saturate(2.0 - abs(dot(beside, N)) / (0.01 * metres));
        sum += lightMap.Load(int3(there, 0)) * same;
        weight += same;
    }
    return sum / weight;
}

#else // PH_BOUNCE_WHOLE
float4 main(Input input) : SV_Target
{
    const int2 here = int2(input.position.xy);
    const float4 seen = seenMap.Load(int3(here, 0));
    const float metres = metresAt(here);
    if (!phIsSeen(seen) || metres <= 0.0)
        return 0.0;
    const float3 N = phSeenNormal(seen);
    const float3 at = pointAt(screenOf(input.position.xy), metres);
    const float2 spot = float2(here) * 0.5;
    const int2 corner = int2(floor(spot));
    const float2 part = spot - float2(corner);
    float4 sum = 0.0;
    float total = 0.0;
    [unroll]
    for (int i = 0; i < 4; ++i)
    {
        const int2 step = int2(i & 1, i >> 1);
        const int2 there = min(corner + step, sizes.zw - 1);
        const int2 whole = wholeOf(there);
        const float4 other = seenMap.Load(int3(whole, 0));
        const float far = metresAt(whole);
        if (!phIsSeen(other) || far <= 0.0)
            continue;
        const float2 share = lerp(1.0 - part, part, float2(step));
        const float3 beside = pointAt(screenOf(float2(whole) + 0.5), far) - at;
        // Something of each, or a thing a pixel wide would have none.
        const float weight = (share.x * share.y + 1e-3) *
                             (pow(saturate(dot(phSeenNormal(other), N)), 8.0) *
                                  saturate(2.0 - abs(dot(beside, N)) / (0.01 * metres)) +
                              1e-4);
        sum += lightMap.Load(int3(there, 0)) * weight;
        total += weight;
    }
    if (total <= 0.0)
        return 0.0;
    sum /= total;
    return float4(min(sum.rgb, 60000.0), saturate(sum.a)) * limits.z;
}
#endif
