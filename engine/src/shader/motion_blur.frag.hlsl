// The steps of PhMotionBlur, one shader each (see the variants in
// CMakeLists.txt):
//   PH_MOTION_SPEED   how far each point is drawn out, and how far away it is
//   PH_MOTION_TILES   the furthest drawn out of a tile, its nearest and furthest
//   PH_MOTION_REACH   the same, for a tile and the ones beside it
//   PH_MOTION_GATHER  the picture drawn out
// A speed is half the way a point is drawn out, in pixels.

Texture2D colorMap : register(t0, space2);
SamplerState colorSmp : register(s0, space2);
Texture2D speedMap : register(t1, space2);
SamplerState speedSmp : register(s1, space2);
Texture2D reachMap : register(t2, space2);
SamplerState reachSmp : register(s2, space2);

cbuffer MotionBlurBlock : register(b0, space3)
{
    float4 start[3]; // PhMotionBlur.cpp's pathOf: rows x, y and w
    float4 along[3];
    float4 amount;   // x: of the way moved, y: the furthest, in pixels, z: whether
                     // the picture had several samples, w: whether speedMap
                     // has what moved by itself
    int4 sizes;      // xy: the picture, z: pixels across a tile
    float4 texel;    // xy: one texel of the picture's copy in uv
};

struct Input
{
    float2 uv : TEXCOORD0;
    float4 position : SV_Position;
};

// Where nothing was drawn, in what a half float holds.
static const float kNothing = 60000.0;

#if defined(PH_MOTION_SPEED)
// colorMap: metres along the view. speedMap: mesh_motion.frag.hlsl's.
float4 main(Input input) : SV_Target
{
    const int2 here = int2(input.position.xy);
    float metres = colorMap.Load(int3(here, 0)).r;
    int2 seen = here; // whose distance that is
    // The edge of a near thing has its colour in it where the one sample of the
    // depth has missed it, and would stay behind.
    if (amount.z > 0.0) {
        const int2 beside[4] = {int2(-1, 0), int2(1, 0), int2(0, -1), int2(0, 1)};
        [unroll]
        for (int i = 0; i < 4; ++i) {
            const int2 there = clamp(here + beside[i], 0, sizes.xy - 1);
            const float other = colorMap.Load(int3(there, 0)).r;
            if (other > 0.0 && (metres <= 0.0 || other < metres)) {
                metres = other;
                seen = there;
            }
        }
    }
    const float2 now = float2(2.0, -2.0) * input.position.xy / float2(sizes.xy) + float2(-1.0, 1.0);
    const float3 at = float3(now, 1.0);
    const float3 far = float3(dot(along[0].xyz, at), dot(along[1].xyz, at), dot(along[2].xyz, at));
    const float3 near = float3(dot(start[0].xyz, at), dot(start[1].xyz, at), dot(start[2].xyz, at));
    // Nothing is infinitely far: only turning the camera moves it.
    const float3 before = metres > 0.0 ? near + metres * far
                                       : (dot(far, far) > 0.0 ? far * kNothing + near : near);
    // What the camera has passed was at its edge.
    const float2 was = before.xy / max(before.z, 1e-3);
    float2 came = now - was;
    if (amount.w > 0.0 && metres > 0.0) {
        // Not where something else is before it.
        const float4 moved = speedMap.Load(int3(seen, 0));
        if (moved.w > 0.5 && abs(moved.z - metres) < 0.01 + 0.01 * metres)
            came = moved.xy;
    }
    float2 speed = came * float2(0.5, -0.5) * float2(sizes.xy) * amount.x;
    const float way = length(speed);
    if (way > amount.y)
        speed *= amount.y / way;
    const float away = metres > 0.0 ? min(metres, kNothing) : kNothing;
    return float4(speed, away, away);
}

#elif defined(PH_MOTION_TILES) || defined(PH_MOTION_REACH)
float4 furthest(float4 a, float4 b)
{
    return float4(dot(b.xy, b.xy) > dot(a.xy, a.xy) ? b.xy : a.xy, min(a.z, b.z), max(a.w, b.w));
}

float4 main(Input input) : SV_Target
{
    const int2 here = int2(input.position.xy);
    float4 most = float4(0.0, 0.0, kNothing, 0.0);
#ifdef PH_MOTION_TILES
    // colorMap: the speeds.
    for (int y = 0; y < sizes.z; ++y)
        for (int x = 0; x < sizes.z; ++x)
            most = furthest(most, colorMap.Load(int3(min(here * sizes.z + int2(x, y), sizes.xy - 1), 0)));
#else
    // colorMap: the tiles.
    const int2 last = (sizes.xy + sizes.z - 1) / sizes.z - 1;
    [unroll]
    for (int y = -1; y <= 1; ++y)
        [unroll]
        for (int x = -1; x <= 1; ++x)
            most = furthest(most, colorMap.Load(int3(clamp(here + int2(x, y), 0, last), 0)));
#endif
    return most;
}

#else // PH_MOTION_GATHER
static const int kSamples = 32;

// How many samples a way of `speed` to either side takes: every pixel of a short
// one, whose ends would show.
int samplesFor(float speed)
{
    return clamp(int(ceil(speed * 2.0)), 2, kSamples);
}

// Beyond the picture it is taken to go on as at its edge: leaving that out would
// make a thing that leaves the picture thinner outside its outline than inside.
float2 inPicture(float2 at)
{
    return clamp(at, 0.5, float2(sizes.xy) - 0.5);
}

float4 colorAt(float2 at)
{
    return colorMap.SampleLevel(colorSmp, at * texel.xy, 0.0);
}

// 1 where `metres` is clearly in front of `own`.
float before(float metres, float own)
{
    return saturate((own - metres) / (0.05 * own) - 1.0);
}

// colorMap: the picture, speedMap: the speeds, reachMap: the tiles' reach.
float4 main(Input input) : SV_Target
{
    const float2 here = input.position.xy;
    const float4 picture = colorMap.Load(int3(here, 0));
    const float4 own = speedMap.Load(int3(here, 0));
    const float4 most = reachMap.Load(int3(int2(here) / sizes.z, 0));
    const float ownSpeed = length(own.xy);
    const float mostSpeed = length(most.xy);
    if (mostSpeed < 0.5)
        return picture;
    // Samples further apart than they reach would show as copies: each point
    // looks at others.
    const float noise = frac(52.9829189 * frac(dot(floor(here), float2(0.06711056, 0.00583715)))) - 0.5;

    // Nothing in reach is in front of anything else: all of it moves as one, and
    // blending may read two pixels at a time.
    if (before(most.z, most.w) <= 0.0) {
        if (ownSpeed < 0.5)
            return picture;
        const int count = clamp(int(ceil(ownSpeed + 0.5)), 2, kSamples);
        const float turn = noise * saturate(ownSpeed / count - 1.0);
        float4 sum = 0.0;
        for (int i = 0; i < count; ++i)
            sum += colorAt(inPicture(here + own.xy * ((i + 0.5 + turn) / count * 2.0 - 1.0)));
        return sum / count;
    }

    // What went past here, itself and what it uncovers.
    float4 behind = picture;
    if (ownSpeed >= 0.5) {
        const int count = samplesFor(ownSpeed);
        const float apart = 2.0 * ownSpeed / count;
        const float turn = noise * saturate(apart * 0.5 - 1.0);
        // As good as nothing, for when all of it is hidden.
        behind = picture * 1e-3;
        float total = 1e-3;
        for (int i = 0; i < count; ++i) {
            const float2 at = inPicture(here + own.xy * ((i + 0.5 + turn) / count * 2.0 - 1.0));
            const float weight = 1.0 - before(speedMap.Load(int3(at, 0)).z, own.z);
            behind += colorAt(at) * weight;
            total += weight;
        }
        behind /= total;
    }

    // What is nearer and drawn out over it: as thin as its way is long.
    if (before(most.z, own.z) <= 0.0)
        return behind;
    const int count = samplesFor(mostSpeed);
    const float apart = 2.0 * mostSpeed / count;
    const float turn = noise * saturate(apart * 0.5 - 1.0);
    float4 over = 0.0;
    float cover = 0.0;
    for (int i = 0; i < count; ++i) {
        const float away = (i + 0.5 + turn) / count * 2.0 - 1.0;
        const float2 at = inPicture(here + most.xy * away);
        const float4 there = speedMap.Load(int3(at, 0));
        const float nearer = before(there.z, own.z);
        [branch]
        if (nearer > 0.0) {
            const float speed = max(length(there.xy), 0.5);
            const float weight = nearer * saturate(speed - abs(away) * mostSpeed + 0.5) *
                                 apart / (2.0 * speed);
            over += colorAt(at) * weight;
            cover += weight;
        }
    }
    return lerp(behind, over / max(cover, 1e-4), saturate(cover));
}
#endif
