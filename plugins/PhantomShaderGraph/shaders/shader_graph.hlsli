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

#include "gradient_noise.hlsli"

// Of no direction at all, `otherwise`.
float3 phGraphNormalize(float3 v, float3 otherwise)
{
    float size = dot(v, v);
    return size > 1e-12 ? v / sqrt(size) : otherwise;
}

// frac(). ⚠️ Not that one: of a negative constant DXC's DXIL has the fraction of
// its magnitude, 0.25 of -0.25 rather than 0.75.
float phGraphFraction(float x) { return x - floor(x); }
float2 phGraphFraction(float2 x) { return x - floor(x); }
float3 phGraphFraction(float3 x) { return x - floor(x); }
float4 phGraphFraction(float4 x) { return x - floor(x); }

bool phGraphHasTexture(int slot) { return ((phTextures.x >> slot) & 1) != 0; }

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

struct PhGraphCells
{
    float distance; // to the middle of the cell the place is in
    float edge;     // to the nearest cell beside it
    float cell;     // a random number of the cell's own, 0 to 1
};

// Each whole number has a point somewhere around it, and a cell is all that is
// nearer to its point than to another. `depth` is 1 in space and 0 on a plane,
// which z has no part in.
PhGraphCells phGraphVoronoi(float3 p, float irregularity, int depth)
{
    p.z *= (float)depth;
    float3 whole = floor(p);
    int3 home = (int3)whole;
    float3 f = p - whole;
    float astray = saturate(irregularity);
    float3 stays = float3(1.0, 1.0, (float)depth);
    float3 ways[27];
    float least = 1e9;
    int nearest = 0;
    int count = 0;
    int z;
    int y;
    int x;
    for (z = -depth; z <= depth; ++z)
        for (y = -1; y <= 1; ++y)
            for (x = -1; x <= 1; ++x)
            {
                int3 beside = int3(x, y, z);
                float3 middle =
                    0.5 + (phGraphHash3(home + beside) - 0.5) * astray;
                float3 way = ((float3)beside + middle - f) * stays;
                ways[count] = way;
                float far = dot(way, way);
                if (far < least)
                {
                    least = far;
                    nearest = count;
                }
                ++count;
            }
    // The border with another is half way between the two points, across the
    // line from one to the other.
    float edge = 1e9;
    for (int i = 0; i < count; ++i)
    {
        float3 between = ways[i] - ways[nearest];
        float far = length(between);
        if (far > 1e-5)
            edge = min(edge, dot(0.5 * (ways[i] + ways[nearest]),
                                 between / far));
    }
    int3 owner = home + int3(nearest % 3 - 1, (nearest / 3) % 3 - 1,
                             nearest / 9 - depth);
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

static const float kPhGraphTurn = 6.28318531;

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
