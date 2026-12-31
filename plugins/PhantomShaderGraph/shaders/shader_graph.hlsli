#ifndef PH_SHADER_GRAPH_HLSLI
#define PH_SHADER_GRAPH_HLSLI

// What the nodes of a shader graph call, whatever the graph is of. What depends
// on that is in shader_graph_surface.hlsli, shader_graph_layer.hlsli and
// shader_graph_particle.hlsli, one of which the generated shader includes after
// its block of values and its textures (PhShaderWriter), so both are known here.
// Each defines the same names:
//
//   PhGraphPoint, phGraphPoint                 the pixel, or the particle; every
//                                              point has uv and position
//   phGraphAspect()                            how many times as wide as high
//                                              what the UV goes across is
//   phGraphTime()                              in seconds
//   phGraphColor(sampled, slot)                a texel of a texture, as the
//   phGraphData(sampled, slot)                 colours of the graph are; as
//                                              numbers
//   phGraphToSignal(color)                     a colour of the graph as seen on
//   phGraphFromSignal(signal)                  screen, and back

#include "coloradjust.hlsli"
#include "gradient_noise.hlsli"

// Of no direction at all, `otherwise`.
float3 phGraphNormalize(float3 v, float3 otherwise)
{
    float size = dot(v, v);
    return size > 1e-12 ? v / sqrt(size) : otherwise;
}

static const float kPhGraphTurn = 6.28318531;

// frac(). ⚠️ Not that one: of a negative constant DXC's DXIL has the fraction of
// its magnitude, 0.25 of -0.25 rather than 0.75.
float phGraphFraction(float x) { return x - floor(x); }
float2 phGraphFraction(float2 x) { return x - floor(x); }
float3 phGraphFraction(float3 x) { return x - floor(x); }
float4 phGraphFraction(float4 x) { return x - floor(x); }

bool phGraphHasTexture(int slot) { return ((phTextures.x >> slot) & 1) != 0; }

// ── Textures read in ways of their own ───────────────────────────────────────

float4 phGraphColor(float4 sampled, int slot);
float4 phGraphData(float4 sampled, int slot);

// `ways` is how far it is from a pixel to the next, across (xy) and down (zw),
// told by who knows: where `uv` jumps, the pixels beside it do not. None at all
// for what has no pixels.
float4 phGraphRead(Texture2D from, SamplerState samples, float2 uv, float4 ways)
{
    if (any(ways != 0.0))
        return from.SampleGrad(samples, uv, ways.xy, ways.zw);
    return from.SampleLevel(samples, uv, 0.0);
}

int phGraphWrap(int index, int count) { return (index % count + count) % count; }

// Of a sheet of pictures, in rows from the top left, the one of that number: no
// other shows at its edges.
float4 phGraphCell(Texture2D from, SamplerState samples, float2 uv, int2 cells,
                   int index, float4 ways)
{
    float2 size;
    from.GetDimensions(size.x, size.y);
    const float2 whole = max(size / (float2)cells, 1.0);
    // As wide as the texels of the copy that is read.
    const float2 texel = max(max(abs(ways.xy), abs(ways.zw)), 1.0 / whole);
    const float2 edge = min(0.5 * max(texel.x * whole.x, texel.y * whole.y) /
                            whole, 0.5);
    const float2 cell = float2(index % cells.x, index / cells.x);
    return phGraphRead(from, samples,
                       (cell + clamp(uv, edge, 1.0 - edge)) / (float2)cells,
                       ways / float4(cells, cells));
}

float4 phGraphFlipbook(Texture2D from, SamplerState samples, float2 uv,
                       int2 cells, int count, float frame, bool blended,
                       float4 ways)
{
    const float whole = floor(frame);
    uv = phGraphFraction(uv);
    const float4 now = phGraphCell(from, samples, uv, cells,
                                   phGraphWrap((int)whole, count), ways);
    if (!blended)
        return now;
    return lerp(now, phGraphCell(from, samples, uv, cells,
                                 phGraphWrap((int)whole + 1, count), ways),
                frame - whole);
}

// A solid, as slices from its front to its back. `ways` is of xy.
float4 phGraphVolume(Texture2D from, SamplerState samples, float3 place,
                     int2 cells, int count, bool repeats, float4 ways)
{
    place = repeats ? phGraphFraction(place) : saturate(place);
    // The middle of a slice is where it is.
    const float depth = place.z * (float)count - 0.5;
    const int before = (int)floor(depth);
    const int2 slices = int2(before, before + 1);
    const int2 there = repeats ? int2(phGraphWrap(slices.x, count),
                                      phGraphWrap(slices.y, count))
                               : clamp(slices, 0, count - 1);
    const float2 uv = float2(place.x, 1.0 - place.y);
    return lerp(phGraphCell(from, samples, uv, cells, there.x, ways),
                phGraphCell(from, samples, uv, cells, there.y, ways),
                depth - (float)before);
}

// How much of each of the three sides of a box shows where a surface faces that
// way.
float3 phGraphSides(float3 normal, float sharpness)
{
    const float3 weights = pow(max(abs(normal), 1e-4), max(sharpness, 1.0));
    return weights / (weights.x + weights.y + weights.z);
}
// Where on the side that `axis` goes through; upright, and not mirrored.
float2 phGraphSide(float3 place, float3 normal, int axis)
{
    const float way = normal[axis] < 0.0 ? -1.0 : 1.0;
    if (axis == 0)
        return float2(place.z * way, -place.y);
    if (axis == 1)
        return float2(place.x * way, -place.z);
    return float2(-place.x * way, -place.y);
}

// What a Texture argument of a Shader Code node is.
struct Texture
{
    Texture2D texels;
    SamplerState samples;
    int slot;

    // As the colours of the graph are, and alpha.
    float4 Sample(float2 uv) { return phGraphColor(Taken(uv), slot); }
    float4 SampleLevel(float2 uv, float level)
    {
        return phGraphColor(texels.SampleLevel(samples, uv, level), slot);
    }
    float4 SampleGrad(float2 uv, float2 across, float2 down)
    {
        return phGraphColor(texels.SampleGrad(samples, uv, across, down), slot);
    }
    // Numbers as they are: a height, a mask.
    float4 Data(float2 uv) { return phGraphData(Taken(uv), slot); }
    float4 Data(float2 uv, float level)
    {
        return phGraphData(texels.SampleLevel(samples, uv, level), slot);
    }
    // In pixels.
    float2 Size()
    {
        float2 size;
        texels.GetDimensions(size.x, size.y);
        return size;
    }
    // Whether there is one: it is white otherwise.
    bool IsSet() { return phGraphHasTexture(slot); }

    float4 Taken(float2 uv)
    {
#if defined(PH_GRAPH_VERTEX) || defined(PH_GRAPH_PARTICLE)
        return texels.SampleLevel(samples, uv, 0.0);
#else
        return texels.Sample(samples, uv);
#endif
    }
};

// ── Noise ────────────────────────────────────────────────────────────────────

// Of whole numbers, by integers: the same on every GPU, unlike sin().
float phGraphHash(int3 cell)
{
    uint3 v = (uint3)cell * uint3(1597334673u, 3812015801u, 2798796415u);
    uint h = v.x ^ v.y ^ v.z;
    h = (h ^ (h >> 16)) * 0x45d9f3bu;
    h = (h ^ (h >> 16)) * 0x45d9f3bu;
    h ^= h >> 16;
    return (float)(h & 0xffffffu) / 16777215.0;
}

float phGraphValueNoise(float3 p)
{
    float3 whole = floor(p);
    int3 c = (int3)whole;
    float3 f = p - whole;
    f = f * f * (3.0 - 2.0 * f);
    float4 a = float4(phGraphHash(c), phGraphHash(c + int3(1, 0, 0)),
                      phGraphHash(c + int3(0, 1, 0)),
                      phGraphHash(c + int3(1, 1, 0)));
    float4 b = float4(phGraphHash(c + int3(0, 0, 1)),
                      phGraphHash(c + int3(1, 0, 1)),
                      phGraphHash(c + int3(0, 1, 1)),
                      phGraphHash(c + int3(1, 1, 1)));
    float4 z = lerp(a, b, f.z);
    float2 y = lerp(z.xy, z.zw, f.y);
    return lerp(y.x, y.y, f.x);
}

// From 0 to 1, finer detail over coarser.
float phGraphNoise(float3 p, int octaves)
{
    float sum = 0.0;
    float weight = 0.5;
    float total = 0.0;
    for (int i = 0; i < octaves; ++i)
    {
        sum += phGraphValueNoise(p) * weight;
        total += weight;
        weight *= 0.5;
        // Off the whole numbers, or every octave would meet at the origin.
        p = p * 2.0 + 17.31;
    }
    return sum / total;
}

// ── Cells ────────────────────────────────────────────────────────────────────

// 0 up to, never at, 1 each.
float3 phGraphHash3(int3 cell)
{
    uint x = pcg((uint)cell.x + pcg((uint)cell.y + pcg((uint)cell.z)));
    uint y = pcg(x);
    return float3((float)(x >> 8), (float)(y >> 8), (float)(pcg(y) >> 8)) /
           16777216.0;
}

// Where a cell's point is, 0 to 1 each way. After `turn` turns it is as far on
// its way to and fro, and after a whole one back.
float3 phGraphCellPoint(int3 cell, float turn)
{
    float3 at = phGraphHash3(cell);
    if (turn == 0.0)
        return at;
    // Half of them set out one way, and half the other.
    float3 way = step(0.5, phGraphHash3(cell + int3(7919, 104729, 1299709)));
    float3 from = asin(clamp(at * 2.0 - 1.0, -1.0, 1.0));
    from = lerp(from, 0.5 * kPhGraphTurn - from, way);
    return 0.5 + 0.5 * sin(from + phGraphFraction(turn) * kPhGraphTurn);
}

struct PhGraphCells
{
    float distance; // to the middle of the cell the place is in
    float edge;     // to the nearest cell beside it
    float cell;     // a random number of the cell's own, 0 to 1
};

// Each whole number has a point somewhere around it, and a cell is all that is
// nearer to its point than to another. `depth` is 1 in space and 0 on a plane,
// which z has no part in.
PhGraphCells phGraphVoronoi(float3 p, float irregularity, float turn,
                            int depth)
{
    p.z *= (float)depth;
    float3 whole = floor(p);
    int3 home = (int3)whole;
    float3 f = p - whole;
    float astray = saturate(irregularity);
    float3 stays = float3(1.0, 1.0, (float)depth);
    float least = 1e9;
    float edge = 1e9;
    float3 nearest = (float3)0.0;
    int3 owner = home;
    // Once for the nearest point and once more for the borders with the others.
    // ⚠️ Not kept in an array in between: AMD's compiler for Direct3D crashes on
    // one that is read by a number where the shader also has a ddx.
    for (int look = 0; look < 2; ++look)
        for (int z = -depth; z <= depth; ++z)
            for (int y = -1; y <= 1; ++y)
                for (int x = -1; x <= 1; ++x)
                {
                    int3 beside = int3(x, y, z);
                    float3 middle =
                        0.5 +
                        (phGraphCellPoint(home + beside, turn) - 0.5) * astray;
                    float3 way = ((float3)beside + middle - f) * stays;
                    if (look == 0)
                    {
                        float far = dot(way, way);
                        if (far < least)
                        {
                            least = far;
                            nearest = way;
                            owner = home + beside;
                        }
                        continue;
                    }
                    // Half way between the two points, across the line from one
                    // to the other.
                    float3 between = way - nearest;
                    float far = length(between);
                    if (far > 1e-5)
                        edge = min(edge, dot(0.5 * (way + nearest), between / far));
                }
    PhGraphCells cells;
    cells.distance = sqrt(least);
    cells.edge = max(edge, 0.0);
    cells.cell = phGraphHash(owner);
    return cells;
}

// ── Checks ───────────────────────────────────────────────────────────────────

// 0 or 1, square by square.
float phGraphHardChecker(float2 p)
{
    float2 cell = floor(p);
    return phGraphFraction((cell.x + cell.y) * 0.5) * 2.0;
}

#ifndef PH_GRAPH_VERTEX
// How much it changes from a pixel to the next, whichever way that is most.
// fwidth() has it up to 1.4 times as much, by the way it goes on screen.
float phGraphPixelWidth(float x) { return length(float2(ddx(x), ddy(x))); }
float2 phGraphPixelWidth(float2 x)
{
    return float2(phGraphPixelWidth(x.x), phGraphPixelWidth(x.y));
}
float3 phGraphPixelWidth(float3 x)
{
    return float3(phGraphPixelWidth(x.xy), phGraphPixelWidth(x.z));
}
float4 phGraphPixelWidth(float4 x)
{
    return float4(phGraphPixelWidth(x.xy), phGraphPixelWidth(x.zw));
}
// How far apart two pixels beside each other are, there.
float phGraphPixelSize(float3 position)
{
    return max(length(ddx(position)), length(ddy(position)));
}

// Blurred to a half where the squares are smaller than a pixel.
float phGraphChecker(float2 p)
{
    float2 width = max(fwidth(p), 1e-6);
    // The box filter of a square wave, over a pixel, in closed form.
    float2 from = phGraphFraction((p - 0.5 * width) * 0.5);
    float2 to = phGraphFraction((p + 0.5 * width) * 0.5);
    float2 i = 2.0 * (abs(from - 0.5) - abs(to - 0.5)) / width;
    return 0.5 - 0.5 * i.x * i.y;
}
#endif

// ── Where to read ────────────────────────────────────────────────────────────

// Angles go counterclockwise on screen, from the right, as a layer turns.


// From a centre, in halves of the height: a circle is one here. Up is up, where
// v goes down.
float2 phGraphFrom(float2 uv, float2 center)
{
    return (uv - center) * float2(phGraphAspect(), -1.0) * 2.0;
}
float2 phGraphBack(float2 offset, float2 center)
{
    return center + offset * 0.5 / float2(phGraphAspect(), -1.0);
}

// 0 to 1 around it.
float phGraphAround(float2 offset)
{
    // atan2() of nothing at all is no number on some GPUs.
    if (dot(offset, offset) < 1e-12)
        return 0.0;
    return phGraphFraction(atan2(offset.y, offset.x) / kPhGraphTurn);
}

float2 phGraphRotate(float2 uv, float2 center, float degrees)
{
    // What is read goes the other way than where it is read.
    float s, c;
    sincos(radians(degrees), s, c);
    float2 p = phGraphFrom(uv, center);
    return phGraphBack(float2(p.x * c + p.y * s, p.y * c - p.x * s), center);
}

// Turned that far in the middle and less and less out to `radius`, in heights.
float2 phGraphTwirl(float2 uv, float2 center, float degrees, float radius)
{
    const float away = length(phGraphFrom(uv, center)) * 0.5;
    const float left = saturate(1.0 - away / max(radius, 1e-5));
    return phGraphRotate(uv, center, degrees * left * left);
}

// As seen on a ball of that radius, 1, or in a hollow one, -1.
float2 phGraphSpherize(float2 uv, float2 center, float amount, float radius)
{
    const float2 p = phGraphFrom(uv, center);
    const float away = length(p) * 0.5 / max(radius, 1e-5);
    if (away < 1e-5 || away >= 1.0)
        return uv;
    const float quarter = kPhGraphTurn * 0.25;
    const float bent =
        amount > 0.0 ? asin(away) / quarter : sin(away * quarter);
    return phGraphBack(p * lerp(1.0, bent / away, saturate(abs(amount))),
                       center);
}

// As between mirrors that meet in the centre: `slices` times the same, each
// with its image beside it. The first begins at that angle.
float2 phGraphKaleidoscope(float2 uv, float2 center, float slices,
                           float degrees)
{
    const float2 p = phGraphFrom(uv, center);
    const float count = max(round(slices), 1.0);
    const float part = phGraphFraction(
        (phGraphAround(p) - degrees / 360.0) * count);
    const float turn = degrees / 360.0 + (0.5 - abs(0.5 - part)) / count;
    float s, c;
    sincos(turn * kPhGraphTurn, s, c);
    return phGraphBack(length(p) * float2(c, s), center);
}

// Out and in from the centre, a wave every `wave` heights, `phase` of them on.
float2 phGraphRipple(float2 uv, float2 center, float amount, float wave,
                     float phase)
{
    const float2 p = phGraphFrom(uv, center);
    const float away = length(p) * 0.5;
    if (away < 1e-5)
        return uv;
    const float shift =
        amount * sin(phGraphFraction(away / max(wave, 1e-5) - phase) *
                     kPhGraphTurn);
    return phGraphBack(p * (1.0 + shift / away), center);
}

float2 phGraphToPolar(float2 uv, float2 center)
{
    float2 p = phGraphFrom(uv, center);
    return float2(phGraphAround(p), length(p));
}

float2 phGraphFromPolar(float2 polar, float2 center)
{
    float s, c;
    sincos(polar.x * kPhGraphTurn, s, c);
    return phGraphBack(float2(c, s) * polar.y, center);
}

float2 phGraphMosaic(float2 uv, float count)
{
    float2 squares = max(count, 1e-3) * float2(phGraphAspect(), 1.0);
    return (floor(uv * squares) + 0.5) / squares;
}

// ── Directions ───────────────────────────────────────────────────────────────

// About an axis, as the rotation of a node turns: about y, z goes to x.
float3 phGraphTurn(float3 v, float3 axis, float degrees)
{
    axis = phGraphNormalize(axis, float3(0.0, 1.0, 0.0));
    float s, c;
    sincos(radians(degrees), s, c);
    return v * c + cross(axis, v) * s + axis * (dot(axis, v) * (1.0 - c));
}

// `detail`, which leans away from `from`, leaning as much away from `base`.
float3 phGraphBlendNormals(float3 from, float3 base, float3 detail)
{
    const float3 both = from + base;
    const float size = 1.0 + dot(from, base);
    if (size < 1e-4)
        return base;
    return phGraphNormalize(detail - both * (dot(both, detail) / size) +
                                base * (2.0 * dot(from, detail)),
                            base);
}

// ── Shapes ───────────────────────────────────────────────────────────────────

// Each says how far outside the shape `p` is, in heights, and below zero inside.
// `p` is from its middle, and `reach` how far it goes from there each way.

float2 phGraphShapePlace(float2 uv, float2 center, float degrees)
{
    float s, c;
    sincos(radians(degrees), s, c);
    float2 p = phGraphFrom(uv, center) * 0.5;
    return float2(p.x * c + p.y * s, p.y * c - p.x * s);
}
float2 phGraphShapeReach(float2 extent)
{
    return max(abs(extent) * 0.5, 1e-5);
}

// Exact of a circle, and near the edge of any other.
float phGraphEllipse(float2 p, float2 reach)
{
    float far = length(p / reach);
    float steep = length(p / (reach * reach));
    return far > 1e-6 ? far * (far - 1.0) / steep : -min(reach.x, reach.y);
}

float phGraphRectangle(float2 p, float2 reach, float rounding)
{
    float corner = saturate(rounding) * min(reach.x, reach.y);
    float2 over = abs(p) - reach + corner;
    return length(max(over, 0.0)) + min(max(over.x, over.y), 0.0) - corner;
}

// Of one as wide as high it is exact.
float phGraphPolygon(float2 p, float2 reach, float sides, float rounding)
{
    float turn = kPhGraphTurn / max(round(sides), 3.0);
    // Its corners are 1 from its middle, its sides this far.
    float side, inner;
    sincos(turn * 0.5, side, inner);
    float slope = side / inner;
    float corner = saturate(rounding) * inner;
    inner -= corner;
    p /= reach;
    // From the top, where a corner is, to the middle of the side it is beside.
    float around = dot(p, p) > 1e-12 ? atan2(p.x, p.y) : 0.0;
    around -= (floor(around / turn) + 0.5) * turn;
    float2 beside = length(p) * float2(cos(around), abs(sin(around)));
    float2 over = beside - float2(inner, min(beside.y, inner * slope));
    float far = beside.x < inner ? beside.x - inner : length(over);
    return (far - corner) * min(reach.x, reach.y);
}

// `sides` points, and between them corners this part as far from the middle. Of
// one as wide as high it is exact.
float phGraphStar(float2 p, float2 reach, float sides, float inner,
                  float rounding)
{
    float turn = kPhGraphTurn / max(round(sides), 3.0);
    float2 tip = float2(1.0, 0.0);
    float2 between;
    sincos(turn * 0.5, between.y, between.x);
    between *= clamp(inner, 1e-3, 1.0);
    // Rounded, it is a smaller one and all that is near it.
    float2 side = between - tip;
    float corner = saturate(rounding) * side.y / length(side);
    float left = 1.0 - saturate(rounding);
    tip *= left;
    side *= left;
    p /= reach;
    // From the point it is beside, to either side alike.
    float around = dot(p, p) > 1e-12 ? atan2(p.x, p.y) : 0.0;
    around -= round(around / turn) * turn;
    float2 from = length(p) * float2(cos(around), abs(sin(around))) - tip;
    float along = saturate(dot(from, side) / max(dot(side, side), 1e-12));
    float far = length(from - side * along);
    bool inside = side.x * from.y - side.y * from.x > 0.0;
    return ((inside ? -far : far) - corner) * min(reach.x, reach.y);
}

// 1 inside, and half at the edge.
float phGraphHardFill(float distance, float softness)
{
    return saturate(0.5 - distance / max(softness, 1e-6));
}
#ifndef PH_GRAPH_VERTEX
float phGraphFill(float distance, float softness)
{
    return phGraphHardFill(distance,
                           max(phGraphPixelWidth(distance), softness));
}
#endif

// ── Tiles ────────────────────────────────────────────────────────────────────

struct PhGraphTile
{
    float2 uv;  // in the tile, 0 to 1
    float edge; // how far its edge is, in rows
    float cell; // a random number of its own, 0 to 1
};

// `count` rows, a tile as many times as wide as it is high; every other row
// half a tile on where they are laid as bricks.
PhGraphTile phGraphBricks(float2 uv, float count, float ratio, float along)
{
    const float wide = max(ratio, 1e-3);
    float2 p = uv * float2(phGraphAspect(), 1.0) * max(count, 0.0);
    p.x /= wide;
    const float row = floor(p.y);
    p.x += along * phGraphFraction(row * 0.5) * 2.0;
    const float2 cell = floor(p);
    PhGraphTile tile;
    tile.uv = p - cell;
    const float2 near = min(tile.uv, 1.0 - tile.uv) * float2(wide, 1.0);
    tile.edge = min(near.x, near.y);
    tile.cell = phGraphHash(int3((int2)cell, 0));
    return tile;
}

// A honeycomb, each cell a corner on top and as wide as 1 of `count`.
PhGraphTile phGraphHexagons(float2 uv, float count)
{
    const float2 p = uv * float2(phGraphAspect(), 1.0) * max(count, 0.0);
    // Two grids of middles, one between the other.
    const float2 apart = float2(1.0, 1.7320508);
    const float2 one = p - (floor(p / apart) + 0.5) * apart;
    const float2 other = p - round(p / apart) * apart;
    const float2 from = dot(one, one) < dot(other, other) ? one : other;
    PhGraphTile tile;
    tile.uv = from / float2(1.0, 1.1547005) + 0.5;
    const float2 way = abs(from);
    tile.edge = max(0.5 - max(way.x, dot(way, float2(0.5, 0.8660254))), 0.0);
    tile.cell = phGraphHash(int3((int2)round((p - from) / apart * 2.0), 1));
    return tile;
}

// How far it is, in rows, from a line that winds without an end: on every
// square two quarters of a circle, this way or that.
float phGraphTruchet(float2 uv, float count, int seed)
{
    const float2 p = uv * float2(phGraphAspect(), 1.0) * max(count, 0.0);
    const float2 cell = floor(p);
    float2 at = p - cell;
    if (phGraphHash(int3((int2)cell, seed)) < 0.5)
        at.x = 1.0 - at.x;
    return min(abs(length(at) - 0.5), abs(length(1.0 - at) - 0.5));
}

// ── Gradients ────────────────────────────────────────────────────────────────

// From the corner, or the edge, the angle comes from to the one it goes to.
float phGraphLinear(float2 uv, float degrees)
{
    float2 way;
    sincos(radians(degrees), way.y, way.x);
    float reach = abs(way.x) * phGraphAspect() + abs(way.y);
    return saturate(dot(phGraphFrom(uv, (float2)0.5), way) / reach * 0.5 + 0.5);
}

float phGraphRadial(float2 uv)
{
    return saturate(length(phGraphFrom(uv, (float2)0.5)));
}

float phGraphAngular(float2 uv, float degrees)
{
    float around = phGraphAround(phGraphFrom(uv, (float2)0.5));
    return phGraphFraction(around - degrees / 360.0);
}

// ── Hue, saturation, value ───────────────────────────────────────────────────

// Each from 0 to 1, but the value of what is brighter than white.
float3 phGraphToHsv(float3 color)
{
    color = max(color, 0.0);
    float most = max(color.r, max(color.g, color.b));
    float range = most - min(color.r, min(color.g, color.b));
    if (range <= 0.0)
        return float3(0.0, 0.0, most);
    float hue;
    if (most == color.r)
        hue = (color.g - color.b) / range;
    else if (most == color.g)
        hue = (color.b - color.r) / range + 2.0;
    else
        hue = (color.r - color.g) / range + 4.0;
    return float3(phGraphFraction(hue / 6.0), range / most, most);
}

float3 phGraphFromHsv(float3 hsv)
{
    float3 around =
        phGraphFraction(hsv.x + float3(0.0, 2.0 / 3.0, 1.0 / 3.0));
    float3 full = saturate(abs(around * 6.0 - 3.0) - 1.0);
    return hsv.z * lerp((float3)1.0, full, hsv.y);
}

float3 phGraphChangeHsv(float3 hsv, float degrees, float saturation,
                        float value)
{
    return float3(phGraphFraction(hsv.x + degrees / 360.0),
                  saturate(hsv.y * saturation), hsv.z * max(value, 0.0));
}

// ── Contrast, and the colour of light ────────────────────────────────────────

// Each number so many times as far from `pivot`, as seen on screen.
float3 phGraphContrast(float3 color, float contrast, float pivot)
{
    return phGraphFromSignal(
        max((phGraphToSignal(color) - pivot) * max(contrast, 0.0) + pivot, 0.0));
}

// Each number anew out of all three, as seen on screen too.
float3 phGraphMixChannels(float3 color, float3 red, float3 green, float3 blue)
{
    const float3 signal = phGraphToSignal(color);
    return phGraphFromSignal(max(
        float3(dot(signal, red), dot(signal, green), dot(signal, blue)), 0.0));
}

// Whatever a graph's colours are, light itself is what adds up.
float3 phGraphToLight(float3 color)
{
    return pow(max(phGraphToSignal(color), 0.0), 2.2);
}
float3 phGraphFromLight(float3 light)
{
    return phGraphFromSignal(pow(max(light, 0.0), 1.0 / 2.2));
}

// What glows at so many kelvin, as CIE x and y (Kim et al., 2002).
float2 phGraphGlow(float kelvin)
{
    const float t = 1000.0 / clamp(kelvin, 1667.0, 25000.0);
    const float x =
        t >= 0.25
            ? ((-0.2661239 * t - 0.2343589) * t + 0.8776956) * t + 0.179910
            : ((-3.0258469 * t + 2.1070379) * t + 0.2226347) * t + 0.240390;
    float4 c = float4(3.0817580, -5.87338670, 3.75112997, -0.37001483);
    if (t >= 1000.0 / 2222.0)
        c = float4(-1.1063814, -1.34811020, 2.18555832, -0.20219683);
    else if (t >= 0.25)
        c = float4(-0.9549476, -1.37418593, 2.09137015, -0.16748867);
    return float2(x, ((c.x * x + c.y) * x + c.z) * x + c.w);
}
float3 phGraphXyz(float2 xy)
{
    return float3(xy.x / xy.y, 1.0, (1.0 - xy.x - xy.y) / xy.y);
}

// As light, its brightest number 1.
float3 phGraphGlowColor(float kelvin)
{
    const float3x3 toRgb = float3x3(3.2409699, -1.5373832, -0.4986108,
                                    -0.9692436, 1.8759675, 0.0415551,
                                    0.0556301, -0.2039770, 1.0569715);
    const float3 light = max(mul(toRgb, phGraphXyz(phGraphGlow(kelvin))), 0.0);
    return light / max(light.r, max(light.g, light.b));
}

// Looked up in a table that is laid out as PhColorLut::layout() has it.
float3 phGraphLookUp(Texture2D from, SamplerState samples, int slot, float3 color, float amount)
{
    if (!phGraphHasTexture(slot))
        return color;
    float2 size;
    from.GetDimensions(size.x, size.y);
    // As many tiles in a row as the root of their number, rounded up: that times
    // the number is the width.
    const float columns = ceil(pow(size.x, 1.0 / 3.0) - 1e-3);
    const float entries = size.x / columns;
    const float3 signal = phGraphToSignal(color);
    const PhColorLutTaps taps = phColorLutTaps(
        signal, float3(entries, columns, size.y / entries));
    const float3 looked = lerp(from.SampleLevel(samples, taps.uvLow, 0.0).rgb,
                               from.SampleLevel(samples, taps.uvHigh, 0.0).rgb,
                               taps.blend);
    return phGraphFromSignal(lerp(signal, looked, saturate(amount)));
}

// How strongly the three kinds of cone answer to a white (Bradford).
float3 phGraphCones(float2 white)
{
    const float3x3 toCones = float3x3(0.8951, 0.2664, -0.1614,
                                      -0.7502, 1.7135, 0.0367,
                                      0.0389, -0.0685, 1.0296);
    return mul(toCones, phGraphXyz(white));
}

// Along a smooth line through what 0, a quarter, a half, three quarters and 1
// become. It rises wherever they do, and goes straight on past both ends.
float3 phGraphCurves(float3 x, float3 y0, float3 y1, float3 y2, float3 y3,
                     float3 y4)
{
    const float3 y[5] = {y0, y1, y2, y3, y4};
    // Starts with something in it for Metal's compiler, as the median's does.
    float3 rise[5] = (float3[5])0;
    rise[0] = y1 - y0;
    rise[4] = y4 - y3;
    int i;
    for (i = 1; i < 4; ++i)
    {
        // The harmonic mean of the ways there and on, and level at a peak.
        const float3 a = y[i] - y[i - 1];
        const float3 b = y[i + 1] - y[i];
        const float3 both = a * b;
        rise[i] = 2.0 * max(both, 0.0) * sign(a + b) / max(abs(a + b), 1e-6);
    }
    float3 along = y0 + 4.0 * (min(x, 0.0) * rise[0] +
                               max(x - 1.0, 0.0) * rise[4]);
    for (i = 0; i < 4; ++i)
    {
        const float3 t = saturate(x * 4.0 - i);
        const float3 way = y[i + 1] - y[i];
        along += t * (rise[i] + t * (3.0 * way - 2.0 * rise[i] - rise[i + 1] +
                                     t * (rise[i] + rise[i + 1] - 2.0 * way)));
    }
    return along;
}

// The colours as they would be had the light they were taken in, of so many
// kelvin and as much greener, been one of 6500.
float3 phGraphWhiteBalance(float3 color, float kelvin, float tint)
{
    const float3x3 toCones = float3x3(0.4226580, 0.4913566, 0.0273645,
                                      0.0556908, 0.9615562, 0.0231894,
                                      0.0213792, 0.0876439, 0.9807434);
    const float3x3 toRgb = float3x3(2.5384480, -1.2934826, -0.0402432,
                                    -0.1460004, 1.1166224, -0.0223285,
                                    -0.0422884, -0.0715901, 1.0225073);
    const float2 white =
        phGraphGlow(kelvin) + float2(0.0, clamp(tint, -1.0, 1.0) * 0.05);
    const float3 cones = mul(toCones, phGraphToLight(color)) *
                         phGraphCones(phGraphGlow(6500.0)) /
                         phGraphCones(white);
    return phGraphFromLight(mul(toRgb, cones));
}

// ── One over another ─────────────────────────────────────────────────────────

// What two colours come to where both are there, as image editors and CSS have
// it. What is brighter than white (an HDR picture) stays so.
float3 phGraphNormal(float3 base, float3 top) { return top; }
float3 phGraphAdd(float3 base, float3 top) { return base + top; }
float3 phGraphSubtract(float3 base, float3 top)
{
    return max(base - top, 0.0);
}
float3 phGraphMultiply(float3 base, float3 top) { return base * top; }
float3 phGraphScreen(float3 base, float3 top)
{
    return base + top * (1.0 - saturate(base));
}
float3 phGraphHardLight(float3 base, float3 top)
{
    return lerp(base * top * 2.0, phGraphScreen(base, top * 2.0 - 1.0),
                step(0.5, top));
}
float3 phGraphOverlay(float3 base, float3 top)
{
    return phGraphHardLight(top, base);
}
float3 phGraphSoftLight(float3 base, float3 top)
{
    float3 b = saturate(base);
    float3 lit = lerp(((16.0 * b - 12.0) * b + 4.0) * b, sqrt(b),
                      step(0.25, b));
    return base + (2.0 * top - 1.0) *
                      lerp(b * (1.0 - b), lit - b, step(0.5, top));
}
float3 phGraphColorDodge(float3 base, float3 top)
{
    float3 lit = min(base / max(1.0 - top, 1e-6), 1.0);
    return max(base, lit);
}
float3 phGraphColorBurn(float3 base, float3 top)
{
    float3 burnt = 1.0 - min((1.0 - base) / max(top, 1e-6), 1.0);
    return lerp(burnt, base, step(1.0, base));
}
float3 phGraphDarken(float3 base, float3 top) { return min(base, top); }
float3 phGraphLighten(float3 base, float3 top) { return max(base, top); }
float3 phGraphDifference(float3 base, float3 top) { return abs(base - top); }
float3 phGraphExclusion(float3 base, float3 top)
{
    return max(base + top - 2.0 * base * top, 0.0);
}

// `both` where both are there, and each by itself where the other is not.
float4 phGraphOver(float4 base, float4 top, float3 both)
{
    float under = saturate(base.a);
    float alpha = top.a + under * (1.0 - top.a);
    float3 color = top.a * lerp(top.rgb, both, under) +
                   (1.0 - top.a) * under * base.rgb;
    return float4(alpha > 0.0 ? color / alpha : (float3)0.0, alpha);
}

// ── Cutting out ──────────────────────────────────────────────────────────────

// Of what is seen on screen, all of it.
float phGraphLuma(float3 signal)
{
    return dot(signal, float3(0.299, 0.587, 0.114));
}
// Its colour without its brightness: blue and red more than that.
float2 phGraphChroma(float3 signal)
{
    return (signal.br - phGraphLuma(signal)) * float2(0.564, 0.713);
}

// How much of the key's colour is in one, 1 in the key itself: how far it goes
// the key's way less how far it goes beside it. Another hue has none, and a
// shadow on the screen half as much when it is half as bright.
float4 phGraphChromaKey(float3 color, float3 key, float tolerance,
                        float softness, float spill)
{
    float3 seen = phGraphToSignal(color);
    float2 way = phGraphChroma(phGraphToSignal(key));
    float reach = length(way);
    if (reach < 1e-3)
        return float4(color, 1.0);
    way /= reach;
    float2 chroma = phGraphChroma(seen);
    float beside = abs(chroma.x * way.y - chroma.y * way.x);
    float much = max(dot(chroma, way) - beside, 0.0);

    float gone = 1.0 - saturate(tolerance);
    float kept = saturate((gone - much / reach) / max(softness, 1e-4));
    // Off it goes, at the same brightness.
    float2 off = way * much * saturate(spill);
    float3 clean = seen - float3(1.402 * off.y,
                                 -0.344 * off.x - 0.714 * off.y,
                                 1.772 * off.x);
    // What is grey is what it was, to the last bit.
    return float4(much > 0.0 ? phGraphFromSignal(max(clean, 0.0)) : color,
                  kept * kept * (3.0 - 2.0 * kept));
}

float phGraphLumaKey(float3 color, float threshold, float softness)
{
    float over = phGraphLuma(phGraphToSignal(color)) - threshold;
    float kept = saturate(over / max(softness, 1e-4) + 0.5);
    return kept * kept * (3.0 - 2.0 * kept);
}

#endif // PH_SHADER_GRAPH_HLSLI
