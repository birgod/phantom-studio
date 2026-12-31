// The steps of PhAmbientOcclusion, one shader each (see the variants in
// CMakeLists.txt), all at half the picture's size:
//   PH_AO_HALF    every other point of the metres along the view
//   PH_AO_TRACE   how much of what is above each point is open
//   PH_AO_SMOOTH  the pattern of that averaged out
// The last two say it in x, and in y how far away it is; and in z how much of
// one light nothing close by is in the way of.
//
// "Practical Realtime Strategies for Accurate Indirect Occlusion", Jimenez et
// al. 2016: along a few lines through a point the highest thing to either side
// is found, and the light between them, weighted as a surface takes it, is an
// integral with a known answer.

Texture2D colorMap : register(t0, space2);
SamplerState colorSmp : register(s0, space2);

cbuffer AmbientOcclusionBlock : register(b0, space3)
{
    // What is seen at (x, y) in -1..1, from the eye:
    //   start * (x, y, 1) + metres * along * (x, y, 1), by rows
    float4 start[3];
    float4 along[3];
    float4 reach; // x: metres, y: the same in half pixels at 1 m (or anywhere,
                  // without perspective), z: whether there is perspective,
                  // w: the exponent
    float4 furthest; // x: how far to look at most, in half pixels
    int4 sizes;   // xy: the picture, zw: half of it
    // Of that light. Everything in the world is from the eye.
    float4 view[3]; // a point to x, y and w of the view
    float4 ahead;   // the way metres are along
    float4 towards; // xyz: the way to the light, w: how many metres of it
};

struct Input
{
    float2 uv : TEXCOORD0;
    float4 position : SV_Position;
};

float metresAt(int2 at)
{
    return colorMap.Load(int3(at, 0)).r;
}

#if defined(PH_AO_HALF)
float4 main(Input input) : SV_Target
{
    return float4(metresAt(min(int2(input.position.xy) * 2, sizes.xy - 1)), 0.0, 0.0, 0.0);
}

#elif defined(PH_AO_TRACE)
static const float kPi = 3.14159265359;
static const int kLines = 2;
static const int kSteps = 4;

float3 rows(float4 by[3], float3 v)
{
    return float3(dot(by[0].xyz, v), dot(by[1].xyz, v), dot(by[2].xyz, v));
}

// The pixel of the picture a half one stands for, in -1..1.
float3 screenAt(int2 at)
{
    const float2 uv = (float2(at) * 2.0 + 0.5) / float2(sizes.xy);
    return float3(uv.x * 2.0 - 1.0, 1.0 - uv.y * 2.0, 1.0);
}

float3 pointAt(int2 at, float metres)
{
    const float3 screen = screenAt(at);
    return rows(start, screen) + metres * rows(along, screen);
}

// Less than 0 where there is nothing.
float metresBeside(int2 at)
{
    if (any(at < 0) || any(at >= sizes.zw))
        return -1.0;
    const float there = metresAt(at);
    return there > 0.0 ? there : -1.0;
}

// From one neighbour or the other, whichever goes on more evenly: across an
// edge there is no surface.
float3 stepTo(int2 here, int2 by, float metres, float3 at)
{
    const float after = metresBeside(here + by);
    const float before = metresBeside(here - by);
    if (after < 0.0 && before < 0.0)
        return pointAt(here + by, metres) - at;
    const bool forwards =
        before < 0.0 || (after > 0.0 && abs(after - metres) < abs(before - metres));
    return forwards ? pointAt(here + by, after) - at : at - pointAt(here - by, before);
}

// How much of the light nothing the view shows is in the way of, within
// `towards.w` of `at`, which is lit from the side `N` is on.
float contactAt(int2 here, float3 at, float3 N, float moved)
{
    static const int kLooks = 12;
    // On the picture, where that line begins and ends.
    const float3 end = at + towards.xyz * towards.w;
    const float2 from = float2(dot(view[0], float4(at, 1.0)), dot(view[1], float4(at, 1.0))) /
                        dot(view[2], float4(at, 1.0));
    float hidden = 0.0;
    float last = dot(ahead.xyz, at);
    for (int n = 0; n < kLooks; ++n)
    {
        // Closer together near the point.
        const float share = (n + moved) / kLooks;
        const float along_ = share * share;
        const float3 there = lerp(at, end, along_);
        const float w = dot(view[2], float4(there, 1.0));
        if (w <= 0.0)
            break;
        // The picture does not say how thick things are. As much as the way to
        // the light goes on into it from one look to the next, or one that went
        // through something would be missed, and hardly more: it may go by
        // behind.
        const float deep = dot(ahead.xyz, there);
        const float thick = max(1.5 * abs(deep - last), 0.1 * towards.w);
        last = deep;
        const float2 screen =
            float2(dot(view[0], float4(there, 1.0)), dot(view[1], float4(there, 1.0))) / w;
        const float2 gone = (screen - from) * float2(0.5, -0.5) * sizes.zw;
        const int2 pixel = here + int2(round(gone));
        if (all(pixel == here))
            continue;
        const float far = metresBeside(pixel);
        if (far <= 0.0)
            continue;
        // A floor that goes on is not in its own way: only what is above it.
        const float before = deep - far;
        const float3 to = pointAt(pixel, far) - at;
        const float above = dot(to, N);
        if (before > 0.0 && before < thick && above > 0.05 * length(to))
            hidden = max(hidden, saturate((1.0 - along_) * 4.0));
    }
    return 1.0 - hidden;
}

float4 main(Input input) : SV_Target
{
    const int2 here = int2(input.position.xy);
    const float metres = metresAt(here);
    if (metres <= 0.0)
        return float4(1.0, 0.0, 1.0, 0.0);
    const float pixels = min(reach.y / (reach.z > 0.5 ? metres : 1.0), furthest.x);
    // So far off that it falls between two pixels.
    const float seen = saturate(pixels * 0.5 - 0.5);
    if (seen <= 0.0 && towards.w <= 0.0)
        return float4(1.0, metres, 1.0, 0.0);

    const float3 screen = screenAt(here);
    const float3 at = pointAt(here, metres);
    const float3 V = -normalize(rows(along, screen));
    const float3 across = stepTo(here, int2(1, 0), metres, at);
    const float3 down = stepTo(here, int2(0, 1), metres, at);
    float3 N = cross(across, down);
    const float size = length(N);
    if (!(size > 0.0))
        return float4(1.0, metres, 1.0, 0.0);
    N /= size;
    if (dot(N, V) < 0.0)
        N = -N;

    // Sixteen ways to look, one for each pixel of a tile the smoothing covers.
    const float turned = ((((here.x + here.y) & 3) << 2) + (here.x & 3)) / 16.0;
    const float moved = ((here.y - here.x) & 3) / 4.0 + 0.125;

    float contact = 1.0;
    if (towards.w > 0.0 && dot(N, towards.xyz) > 0.0)
        contact = contactAt(here, at, N, moved);
    if (seen <= 0.0)
        return float4(1.0, metres, contact, 0.0);

    float open = 0.0;
    [unroll]
    for (int i = 0; i < kLines; ++i) {
        const float angle = (i + turned) * kPi / kLines;
        const float2 way = float2(cos(angle), sin(angle));
        // The same way in the world, square to the line of sight.
        const float3 screenWay = float3(way.x, -way.y * sizes.x / sizes.y, 0.0);
        float3 side = rows(start, screenWay) + metres * rows(along, screenWay);
        side = normalize(side - V * dot(side, V));
        const float3 axis = cross(side, V);
        const float3 within = N - axis * dot(N, axis);
        const float amount = length(within);
        if (amount < 1e-4)
            continue;
        const float cosine = saturate(dot(within, V) / amount);
        const float sine = dot(within, side) / amount;
        const float tilt = (sine < 0.0 ? -1.0 : 1.0) * acos(cosine);
        const float3 surface = side * cosine - V * sine;

        // The cosines of the horizons, from the surface's own on.
        const float2 lowest = float2(cos(tilt + kPi * 0.5), cos(tilt - kPi * 0.5));
        float2 horizon = lowest;
        [unroll]
        for (int n = 0; n < kSteps; ++n) {
            // Closer together near the point, where a contact is.
            const float share = (n + moved) / kSteps;
            const float2 offset = way * max(share * share * pixels, 1.0 + n);
            [unroll]
            for (int sideOf = 0; sideOf < 2; ++sideOf) {
                const int2 there = here + int2(round(sideOf == 0 ? offset : -offset));
                if (any(there < 0) || any(there >= sizes.zw))
                    continue;
                const float far = metresAt(there);
                if (far <= 0.0)
                    continue;
                const float3 to = pointAt(there, far) - at;
                const float gone = length(to);
                // What is further than the reach fades out, or a wall would
                // darken what it only stands before in the picture. Later than
                // it seems it should: as an angle it is soon next to nothing.
                const float weight = saturate((1.0 - gone / reach.x) / 0.25);
                // By how high it is above the surface: a sample is a whole
                // pixel, so a little beside the line, and a slanted floor would
                // stand up there if its own angle were taken.
                const float2 seenFrom = float2(dot(to, surface), dot(to, N) / amount);
                const float cosineTo = dot(seenFrom, float2(-sine, cosine)) /
                                       max(length(seenFrom), 1e-6);
                if (sideOf == 0)
                    horizon.x = max(horizon.x, lerp(lowest.x, cosineTo, weight));
                else
                    horizon.y = max(horizon.y, lerp(lowest.y, cosineTo, weight));
            }
        }
        const float2 h = float2(acos(clamp(horizon.x, -1.0, 1.0)), -acos(clamp(horizon.y, -1.0, 1.0)));
        const float2 arc = (cosine + 2.0 * h * sin(tilt) - cos(2.0 * h - tilt)) * 0.25;
        open += amount * (arc.x + arc.y);
    }
    // Not held to 1 yet: one pixel's few lines come out on either side of it,
    // and only their average is right.
    return float4(lerp(1.0, open / kLines, seen), metres, contact, 0.0);
}

#else // PH_AO_SMOOTH
// What goes evenly across a picture of a plane.
float evenly(float metres)
{
    return reach.z > 0.5 ? 1.0 / metres : metres;
}

// By how much `evenly` grows from one pixel to the next, by the neighbour that
// is more like this one.
float slope(int2 here, int2 by, float own)
{
    const float after = colorMap.Load(int3(min(here + by, sizes.zw - 1), 0)).g;
    const float before = colorMap.Load(int3(max(here - by, 0), 0)).g;
    const float up = after > 0.0 ? evenly(after) - own : 1e6;
    const float down = before > 0.0 ? own - evenly(before) : 1e6;
    const float least = abs(up) < abs(down) ? up : down;
    return abs(least) < 1e6 ? least : 0.0;
}

float4 main(Input input) : SV_Target
{
    const int2 here = int2(input.position.xy);
    const float4 own = colorMap.Load(int3(here, 0));
    if (own.y <= 0.0)
        return own;
    // One tile of the pattern, whichever pixel it is centred on. Only of what
    // goes on from here, give or take: another thing is not what this one is
    // next to, and a floor seen at a low angle still is one.
    const float level = evenly(own.y);
    const float2 slopes = float2(slope(here, int2(1, 0), level), slope(here, int2(0, 1), level));
    const float tolerance = max(reach.x * 0.2, own.y * 0.02);
    float sum = 0.0, total = 0.0;
    float2 near = 0.0; // of the light, and by how much
    [unroll]
    for (int y = -2; y <= 2; ++y)
        [unroll]
        for (int x = -2; x <= 2; ++x) {
            const float3 there = colorMap.Load(int3(clamp(here + int2(x, y), 0, sizes.zw - 1), 0)).rgb;
            const float edge = (abs(x) == 2 ? 0.5 : 1.0) * (abs(y) == 2 ? 0.5 : 1.0);
            const float expected = level + dot(slopes, float2(x, y));
            if (there.y <= 0.0 || expected <= 0.0)
                continue;
            const float off = abs(there.y - evenly(expected));
            const float weight = edge * saturate(2.0 - 2.0 * off / tolerance);
            sum += there.x * weight;
            total += weight;
            // It has an edge to keep.
            const float narrow = abs(x) <= 1 && abs(y) <= 1
                                     ? (x == 0 ? 2.0 : 1.0) * (y == 0 ? 2.0 : 1.0) * weight
                                     : 0.0;
            near += float2(there.z, 1.0) * narrow;
        }
    return float4(pow(saturate(total > 0.0 ? sum / total : own.x), reach.w), own.y,
                  near.y > 0.0 ? near.x / near.y : own.z, 0.0);
}
#endif
