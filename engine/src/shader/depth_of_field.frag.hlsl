// The steps of PhDepthOfField, one shader each (see the variants in
// CMakeLists.txt). At half the picture's size but for the last:
//   PH_DOF_SPLIT   the picture and how far each of its points is spread
//   PH_DOF_TILES   the furthest any point of a tile is
//   PH_DOF_REACH   the same, for a tile and the ones it can be reached from
//   PH_DOF_GATHER  what is spread over a point, before and behind the focus
//   PH_DOF_SMOOTH  the gaps between its samples closed
//   PH_DOF_MIX     the result over the sharp picture
// A spread is the radius of a disc in pixels of the full picture: below 0
// nearer than the focus, above it further. The colours are premultiplied light.

Texture2D colorMap : register(t0, space2);
SamplerState colorSmp : register(s0, space2);
Texture2D secondMap : register(t1, space2);
SamplerState secondSmp : register(s1, space2);
Texture2D thirdMap : register(t2, space2);
SamplerState thirdSmp : register(s2, space2);

cbuffer DepthOfFieldBlock : register(b0, space3)
{
    float4 lens;  // x: metres to the focus, y: spread at infinity, z: the most
    int4 sizes;   // xy: the picture, zw: half of it
    int4 tiles;   // x: pixels across a tile, yz: how many tiles
    // xy: one texel of the half-size textures in uv, zw: how much of its radius
    // a disc has across and down
    float4 texel;
};

struct Input
{
    float2 uv : TEXCOORD0;
    float4 position : SV_Position;
};

struct Layers
{
    float4 color : SV_Target0;
    // The spread, or after the gathering how much of the point the near covers.
    float2 spread : SV_Target1;
};

float spreadAt(float metres)
{
    const float spread = metres > 0.0 ? lens.y * (1.0 - lens.x / metres) : lens.y;
    return clamp(spread, -lens.z, lens.z);
}

#if defined(PH_DOF_SPLIT)
// colorMap: the picture, secondMap: metres along the view.
Layers main(Input input)
{
    const int2 corner = int2(input.position.xy) * 2;
    float4 colors[4];
    float spreads[4];
    float most = 0.0;
    int i;
    [unroll]
    for (i = 0; i < 4; ++i) {
        const int2 at = min(corner + int2(i & 1, i >> 1), sizes.xy - 1);
        // One infinite or undefined pixel would spread over its whole disc.
        colors[i] = min(max(colorMap.Load(int3(at, 0)), 0.0), 60000.0);
        spreads[i] = spreadAt(secondMap.Load(int3(at, 0)).r);
        if (abs(spreads[i]) > abs(most))
            most = spreads[i];
    }
    // Only of what is as far: a sharp edge mixed in here would be a halo.
    float4 sum = 0.0;
    float total = 0.0;
    [unroll]
    for (i = 0; i < 4; ++i) {
        const float weight = saturate(1.0 - 0.5 * abs(spreads[i] - most)) + 1e-4;
        sum += colors[i] * weight;
        total += weight;
    }
    Layers result;
    result.color = sum / total;
    result.spread = float2(most, 0.0);
    return result;
}

#elif defined(PH_DOF_TILES)
// colorMap: the spreads. x: the furthest of the near, y: of the far.
float2 main(Input input) : SV_Target
{
    const int2 corner = int2(input.position.xy) * tiles.x;
    float2 most = 0.0;
    for (int y = 0; y < tiles.x; ++y)
        for (int x = 0; x < tiles.x; ++x) {
            const int2 at = min(corner + int2(x, y), sizes.zw - 1);
            const float spread = colorMap.Load(int3(at, 0)).r;
            most = max(most, float2(-spread, spread));
        }
    return most;
}

#elif defined(PH_DOF_REACH)
// colorMap: the tiles. What is near is spread over what is beside it; what is
// far only over what is as far, whose own spread is enough to go by.
float2 main(Input input) : SV_Target
{
    const int2 here = int2(input.position.xy);
    float2 most = colorMap.Load(int3(here, 0)).rg;
    [unroll]
    for (int y = -2; y <= 2; ++y)
        [unroll]
        for (int x = -2; x <= 2; ++x) {
            const int2 at = clamp(here + int2(x, y), 0, tiles.yz - 1);
            most.x = max(most.x, colorMap.Load(int3(at, 0)).r);
        }
    return most;
}

#elif defined(PH_DOF_GATHER) || defined(PH_DOF_SMOOTH)
static const float kTau = 6.28318530718;
static const int kRings = 7;

// The disc a point is gathered from, in pixels of the half-size picture, from
// here on. A disc's edge is one pixel soft, so half of one more than reaches.
struct Disc
{
    float radius;
    int rings;
    float step; // from a ring to the next
};

Disc discFor(float reach)
{
    Disc disc;
    disc.radius = reach + 0.5;
    // Closer together the smaller it is: that is where a corner shows.
    disc.rings = clamp(int(ceil(2.0 + disc.radius / 4.5)), 2, kRings);
    // Rings of equal width; every sample stands for as much of the disc.
    disc.step = disc.radius / (disc.rings + 0.5);
    return disc;
}

// The tiles' reach at a point whose own spread is `spread`.
float reachAt(Texture2D reaches, int2 at, float spread)
{
    return max(reaches.Load(int3(at / tiles.x, 0)).r * 0.5, max(spread, 0.0));
}

#ifdef PH_DOF_GATHER
// colorMap: half the picture, secondMap: its spreads, thirdMap: the reach.
Layers main(Input input)
{
    const int2 here = int2(input.position.xy);
    const float4 own = colorMap.Load(int3(here, 0));
    const float ownSpread = secondMap.Load(int3(here, 0)).r * 0.5;

    Layers result;
    result.color = own;
    result.spread = 0.0;
    const float reach = reachAt(thirdMap, here, ownSpread);
    if (reach < 0.25)
        return result;

    const Disc disc = discFor(reach);
    // As much of the disc as one sample stands for, over pi.
    const float share = disc.radius * disc.radius / (1.0 + 3.0 * disc.rings * (disc.rings + 1));

    float4 behind = 0.0, before = 0.0;
    float behindTotal = 0.0, beforeTotal = 0.0;
    for (int ring = 0; ring <= disc.rings; ++ring) {
        const int around = max(ring * 6, 1);
        const float away = disc.step * ring;
        // Each sample is the last one turned on; every other ring starts half
        // a sample round.
        const float turn = kTau / around;
        float2 offset = away * float2(cos(turn * 0.5 * (ring & 1)), sin(turn * 0.5 * (ring & 1)));
        const float2 turned = float2(cos(turn), sin(turn));
        for (int n = 0; n < around; ++n) {
            const int2 at = clamp(int2(floor(input.position.xy + offset * texel.zw)), 0, sizes.zw - 1);
            offset = float2(offset.x * turned.x - offset.y * turned.y,
                            offset.x * turned.y + offset.y * turned.x);
            const float spread = secondMap.Load(int3(at, 0)).r * 0.5;

            // Behind the focus a point is hidden by what is nearer, so nothing
            // reaches a point that is itself sharper.
            const float far = saturate(max(min(ownSpread, spread), 0.0) - away + 0.5);
            const float farWeight = spread >= 0.0 || ring == 0 ? far : 0.0;

            // Before it a point's light covers whatever its disc does, thinner
            // the larger that is.
            const float wide = max(-spread, 0.5);
            const float nearWeight = saturate(wide - away + 0.5) * saturate(-spread * 2.0) *
                                     share / (wide * wide + 1.0 / 12.0);
            [branch]
            if (farWeight + nearWeight > 0.0) {
                const float4 color = colorMap.Load(int3(at, 0));
                behind += color * farWeight;
                behindTotal += farWeight;
                before += color * nearWeight;
                beforeTotal += nearWeight;
            }
        }
    }
    behind = behindTotal > 0.0 ? behind / behindTotal : own;
    const float cover = saturate(beforeTotal);
    result.color = lerp(behind, before / max(beforeTotal, 1e-4), cover);
    // y: how much of the colour is blurred, for the next step.
    result.spread = float2(cover, saturate(max(ownSpread, 0.0) + cover));
    return result;
}

#else
// colorMap: what was gathered, secondMap: how much of it is near and blurred,
// thirdMap: the reach. A bright point smaller than the space between two
// samples has become the pattern of the samples: each of its dots is widened
// until they meet.
Layers main(Input input)
{
    const int2 here = int2(input.position.xy);
    const float2 own = secondMap.Load(int3(here, 0)).rg;
    // Its own spread is no longer there; the tile's is at least as wide.
    const float2 most = thirdMap.Load(int3(here / tiles.x, 0)).rg * 0.5;
    const float wide = clamp(discFor(max(most.x, own.y > 0.0 ? most.y : 0.0)).step, 1.0, 5.0);

    float4 color = 0.0;
    float total = 0.0, cover = 0.0, covered = 0.0;
    const int across = int(ceil(wide));
    for (int y = -across; y <= across; ++y)
        for (int x = -across; x <= across; ++x) {
            // Round, or a small disc would come out square.
            const float weight = saturate(1.0 - length(float2(x, y) / texel.zw) / (wide + 0.5));
            const int3 at = int3(clamp(here + int2(x, y), 0, sizes.zw - 1), 0);
            const float2 layer = secondMap.Load(at).rg;
            // Not of what is sharp: that would be a halo round it.
            const float blurred = weight * (layer.y + 1e-3);
            color += colorMap.Load(at) * blurred;
            total += blurred;
            cover += layer.x * weight;
            covered += weight;
        }
    Layers result;
    result.color = color / total;
    result.spread = float2(cover / covered, 0.0);
    return result;
}
#endif

#else // PH_DOF_MIX
// colorMap: the smoothed layers, secondMap: how much of them is near, thirdMap:
// metres along the view, fourthMap: the picture.
Texture2D fourthMap : register(t3, space2);
SamplerState fourthSmp : register(s3, space2);

float4 main(Input input) : SV_Target
{
    const int3 here = int3(input.position.xy, 0);
    const float4 sharp = fourthMap.Load(here);
    // The textures may be larger than what is in them.
    const float2 at = clamp(input.position.xy * 0.5, 0.5, float2(sizes.zw) - 0.5);
    const float4 blurred = colorMap.SampleLevel(colorSmp, at * texel.xy, 0.0);
    const float cover = secondMap.SampleLevel(secondSmp, at * texel.xy, 0.0).r;
    const float far = smoothstep(0.5, 2.0, spreadAt(thirdMap.Load(here).r));
    return lerp(sharp, blurred, far + cover - far * cover);
}
#endif
