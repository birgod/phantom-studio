#ifndef PH_SHADER_GRAPH_HLSLI
#define PH_SHADER_GRAPH_HLSLI

// What the nodes of a shader graph call, whatever the graph is of. What depends
// on that is in shader_graph_surface.hlsli and shader_graph_layer.hlsli, one of
// which the generated shader includes after its MaterialBlock and textures
// (PhShaderWriter), so both are known here. Each defines the same names:
//
//   PhGraphInput, PhGraphPoint, phGraphPoint   the pixel; every point has uv
//                                              and position
//   phGraphAspect()                            how many times as wide as high
//                                              what the UV goes across is
//   phGraphTime()                              in seconds
//   phGraphColor(sampled, slot)                a texel of a texture, as the
//   phGraphData(sampled, slot)                 colours of the graph are; as
//                                              numbers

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

// ── Checks ───────────────────────────────────────────────────────────────────

// 0 or 1, square by square, blurred to a half where the squares are smaller
// than a pixel.
float phGraphChecker(float2 p)
{
    float2 width = max(fwidth(p), 1e-6);
    // The box filter of a square wave, over a pixel, in closed form.
    float2 from = phGraphFraction((p - 0.5 * width) * 0.5);
    float2 to = phGraphFraction((p + 0.5 * width) * 0.5);
    float2 i = 2.0 * (abs(from - 0.5) - abs(to - 0.5)) / width;
    return 0.5 - 0.5 * i.x * i.y;
}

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

#endif // PH_SHADER_GRAPH_HLSLI
