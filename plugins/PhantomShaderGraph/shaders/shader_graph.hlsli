#ifndef PH_SHADER_GRAPH_HLSLI
#define PH_SHADER_GRAPH_HLSLI

// What the nodes of a shader graph call, whatever the graph is of. What depends
// on that is in shader_graph_surface.hlsli and shader_graph_layer.hlsli, one of
// which the generated shader includes after its MaterialBlock and textures
// (PhShaderWriter), so both are known here. Each defines the same names:
//
//   PhGraphInput, PhGraphPoint, phGraphPoint   the pixel; every point has uv
//                                              and position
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
    float2 i = 2.0 * (abs(frac((p - 0.5 * width) * 0.5) - 0.5) -
                      abs(frac((p + 0.5 * width) * 0.5) - 0.5)) / width;
    return 0.5 - 0.5 * i.x * i.y;
}

#endif // PH_SHADER_GRAPH_HLSLI
