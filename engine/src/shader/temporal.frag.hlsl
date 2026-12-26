// The picture laid over the ones before it (PhTemporalAntialias). Each was drawn
// a little to one side of the last, so together they see between the pixels.
#include "motion_path.hlsli"

Texture2D colorMap : register(t0, space2);
SamplerState colorSmp : register(s0, space2);
Texture2D metresMap : register(t1, space2);
SamplerState metresSmp : register(s1, space2);
// mesh_motion.frag.hlsl's.
Texture2D movedMap : register(t2, space2);
SamplerState movedSmp : register(s2, space2);
Texture2D beforeMap : register(t3, space2);
SamplerState beforeSmp : register(s3, space2);
// Of the pictures before, Output's noted and thin.
Texture2D notedMap : register(t4, space2);
SamplerState notedSmp : register(s4, space2);
Texture2D thinMap : register(t5, space2);
SamplerState thinSmp : register(s5, space2);

cbuffer TemporalBlock : register(b0, space3)
{
    float4 start[3]; // phWasAt's
    float4 along[3];
    float4 amount;   // x: how much of the pictures before stays, y: whether
                     // movedMap has anything, z: whether there is one before
    int4 sizes;      // xy: the picture
    float4 aside;    // xy: how much further to the side the picture before was
                     // drawn than this one, in pixels
};

struct Input
{
    float2 uv : TEXCOORD0;
    float4 position : SV_Position;
};

struct Output
{
    float4 color : SV_Target0;
    // Something thinner than a pixel is not in every picture. x: how far away
    // one that stands still was last seen here, y: how sure it is that it comes
    // again. z: how bright the picture was before it was laid over the others,
    // w: how far away the nearest was, below 0 for what moved by itself.
    float4 noted : SV_Target1;
    float4 thin : SV_Target2; // its colour
};

// Surer with each picture it is in, and less so with each it is not. What bends
// moves without a word, and is not at one place for long enough.
static const float kSeen = 0.2;
static const float kMissed = 0.1;
static const float kSure = 0.5;

// A lamp a thousand times as bright as white would flicker for as long: above
// white only so much more counts. Below it light is as it is. As how bright it
// is and of what hue: between black and white there is every colour otherwise.
float brightest(float3 color) { return max(color.r, max(color.g, color.b)); }
float4 held(float4 color)
{
    color = max(color, 0.0);
    const float most = brightest(color.rgb);
    if (most > 1.0)
        color.rgb *= (2.0 - 1.0 / most) / most;
    return float4(dot(color.rgb, float3(0.25, 0.5, 0.25)), 0.5 * (color.r - color.b),
                  dot(color.rgb, float3(-0.25, 0.5, -0.25)), color.a);
}
float4 letGo(float4 color)
{
    const float rest = color.x - color.z;
    color.rgb = max(float3(rest + color.y, color.x + color.z, rest - color.y), 0.0);
    const float most = brightest(color.rgb);
    if (most > 1.0)
        color.rgb *= 1.0 / max(2.0 - most, 1.0 / kNothing) / most;
    return color;
}

float4 colorAt(int2 at)
{
    return held(colorMap.Load(int3(clamp(at, 0, sizes.xy - 1), 0)));
}

// Whether `moved` (mesh_motion.frag.hlsl's) is of what is so far away.
bool isOf(float4 moved, float metres)
{
    return metres > 0.0 && moved.w > 0.5 && abs(moved.z - metres) < 0.01 + 0.01 * metres;
}

bool isBehind(int2 at, float metres)
{
    const float away = metresMap.Load(int3(clamp(at, 0, sizes.xy - 1), 0)).r;
    return away <= 0.0 || away > metres * 1.03;
}

// Sharper than a blend of four, which would wear away what moves for long. By
// Catmull and Rom, in five blends, without the corners.
float4 beforeAt(float2 at)
{
    const float2 size = float2(sizes.xy);
    const float2 middle = floor(at - 0.5) + 0.5;
    const float2 f = at - middle;
    const float2 w0 = f * (-0.5 + f * (1.0 - 0.5 * f));
    const float2 w1 = 1.0 + f * f * (-2.5 + 1.5 * f);
    const float2 w2 = f * (0.5 + f * (2.0 - 1.5 * f));
    const float2 w3 = f * f * (-0.5 + 0.5 * f);
    const float2 w12 = w1 + w2;
    const float2 p0 = (middle - 1.0) / size;
    const float2 p12 = (middle + w2 / w12) / size;
    const float2 p3 = (middle + 2.0) / size;
    float4 sum = beforeMap.SampleLevel(beforeSmp, p12, 0.0) * w12.x * w12.y;
    sum += beforeMap.SampleLevel(beforeSmp, float2(p0.x, p12.y), 0.0) * w0.x * w12.y;
    sum += beforeMap.SampleLevel(beforeSmp, float2(p3.x, p12.y), 0.0) * w3.x * w12.y;
    sum += beforeMap.SampleLevel(beforeSmp, float2(p12.x, p0.y), 0.0) * w12.x * w0.y;
    sum += beforeMap.SampleLevel(beforeSmp, float2(p12.x, p3.y), 0.0) * w12.x * w3.y;
    const float total = w12.x * w12.y + (w0.x + w3.x) * w12.y + w12.x * (w0.y + w3.y);
    return held(sum / total);
}

Output main(Input input)
{
    const int2 here = int2(input.position.xy);
    const float4 own = colorAt(here);

    // What is round it, and the nearest of it: an edge moves with what is in
    // front.
    float4 least = own, most = own, sum = 0.0, squares = 0.0;
    float metres = 0.0;
    int2 seen = here;
    [unroll]
    for (int y = -1; y <= 1; ++y)
        [unroll]
        for (int x = -1; x <= 1; ++x)
        {
            const int2 there = clamp(here + int2(x, y), 0, sizes.xy - 1);
            const float4 color = colorAt(there);
            least = min(least, color);
            most = max(most, color);
            sum += color;
            squares += color * color;
            const float away = metresMap.Load(int3(there, 0)).r;
            if (away > 0.0 && (metres <= 0.0 || away < metres))
            {
                metres = away;
                seen = there;
            }
        }

    float4 moved = amount.y > 0.0 ? movedMap.Load(int3(seen, 0)) : 0.0;
    bool isItself = isOf(moved, metres);
    // But what moves beside something that does not goes its own way.
    if (!isItself && amount.y > 0.0)
    {
        const float away = metresMap.Load(int3(here, 0)).r;
        const float4 mine = movedMap.Load(int3(here, 0));
        if (isOf(mine, away))
        {
            moved = mine;
            metres = away;
            seen = here;
            isItself = true;
        }
    }

    // Thinner than a pixel is what has nothing beside it on either side: past
    // an edge there is nothing on one side only.
    bool isThin = false;
    if (!isItself && metres > 0.0)
    {
        static const int2 kSides[4] = {int2(1, 0), int2(0, 1), int2(1, 1), int2(1, -1)};
        [unroll]
        for (int s = 0; s < 4; ++s)
            isThin = isThin || (isBehind(seen + kSides[s], metres) && isBehind(seen - kSides[s], metres));
    }

    const float2 now = float2(2.0, -2.0) * (float2(seen) + 0.5) / float2(sizes.xy) + float2(-1.0, 1.0);
    float2 came = phCame(start, along, now, metres, moved) * float2(0.5, -0.5) * float2(sizes.xy);
    float2 was = input.position.xy - came;

    Output output;
    output.color = letGo(own);
    output.noted = float4(isThin ? float2(min(metres, kNothing), kSeen) : (float2)0.0, own.x,
                          min(metres, kNothing) * (isItself ? -1.0 : 1.0));
    output.thin = isThin ? colorAt(seen) : 0.0;
    if (amount.z <= 0.0 || any(was < 0.0) || any(was >= float2(sizes.xy)))
        return output;

    float4 noted = notedMap.Load(int3(was, 0));
    bool isMissing = noted.y > 0.0 && !isItself && !isThin && (metres <= 0.0 || noted.x * 1.03 < metres);
    if (isMissing)
    {
        // It did not come the way of what is behind it.
        const float2 mid = float2(2.0, -2.0) * input.position.xy / float2(sizes.xy) + float2(-1.0, 1.0);
        const float2 thinCame = phCame(start, along, mid, noted.x, 0.0) * float2(0.5, -0.5) * float2(sizes.xy);
        const float2 thinWas = input.position.xy - thinCame;
        const float4 there = notedMap.Load(int3(thinWas, 0));
        isMissing = there.y > 0.0 && abs(there.x - noted.x) < 0.03 * noted.x;
        if (isMissing)
        {
            noted = there;
            came = thinCame;
            was = thinWas;
        }
    }
    if (isMissing)
    {
        // It has its own colour, not that of what went past before it.
        const float4 thin = thinMap.Load(int3(was, 0));
        output.noted.xy = float2(noted.x, max(noted.y - kMissed, 0.0));
        output.thin = thin;
        if (noted.y >= kSure)
        {
            least = min(least, thin);
            most = max(most, thin);
        }
    }
    else if (isThin && abs(noted.x - metres) < 0.03 * metres)
        output.noted.y = min(noted.y + kSeen, 1.0);

    float4 before;
    const float way = length(came);
    if (way < 0.01)
    {
        // As it is, not blended with its neighbours again and again.
        before = held(beforeMap.Load(int3(here, 0)));
    }
    else
    {
        before = beforeAt(was);
        // Something else may have been there: no other colour than there is
        // round here now. The faster, the less it is let stray.
        if (!isMissing)
        {
            const float4 mean = sum / 9.0;
            const float4 spread = sqrt(max(squares / 9.0 - mean * mean, 0.0)) * lerp(2.0, 1.25, saturate(way));
            least = max(least, mean - spread);
            most = min(most, mean + spread);
        }
    }
    before = clamp(before, least, most);

    // A shadow, a film or what is seen through changes and says nothing of it,
    // but it is as bright as nothing round here was in the picture before.
    float leastBright = kNothing, mostBright = 0.0, brightThen = 0.0;
    bool isSame = !isItself;
    // Where the same was drawn then, between the pixels.
    const float2 corner = was + aside.xy - 1.5;
    const int2 first = int2(floor(corner));
    const float2 past = corner - float2(first);
    [unroll]
    for (int q = 0; q < 4; ++q)
        [unroll]
        for (int p = 0; p < 4; ++p)
        {
            const float2 there = notedMap.Load(int3(clamp(first + int2(p, q), 0, sizes.xy - 1), 0)).zw;
            const float2 part = float2(p == 0 ? 1.0 - past.x : p == 3 ? past.x : 1.0,
                                       q == 0 ? 1.0 - past.y : q == 3 ? past.y : 1.0);
            brightThen += there.x * part.x * part.y;
            if (min(part.x, part.y) < 0.5)
                continue;
            leastBright = min(leastBright, there.x);
            mostBright = max(mostBright, there.x);
            if (isItself && there.y < 0.0 && abs(there.y + metres) < 0.1 * metres)
                isSame = true;
        }
    // Something that moved was here, and before it something else.
    if (!isItself && noted.w < 0.0)
        isSame = false;
    float share = isSame ? amount.x : 0.0;
    if (!isThin && !isMissing)
    {
        const float strayed = max(leastBright - own.x, own.x - mostBright);
        share *= 1.0 - saturate(strayed * 20.0 - 0.2);
        // Nor is all of it brighter or darker than it was.
        const float range = max(mostBright, most.x) - min(leastBright, least.x);
        share *= 1.0 - smoothstep(0.15, 0.35, abs(sum.x - brightThen) / 9.0 / (range + 0.02));
    }
    output.color = letGo(lerp(own, before, share));
    return output;
}
