#include "color2d.hlsli"

cbuffer MaterialBlock : register(b0, space3)
{
    float4 lowColor;  // tint and opacity already applied
    float4 highColor;
    float4 params;    // xy: cells across the node, z: phase fraction, w: roughness
    int4 config;      // x: type, y: octaves, z: seed, w: phase integer
};

struct Input
{
    float2 texCoord : TEXCOORD0;
};

static const int kWhite = 0;
static const int kValue = 1;
static const int kPerlin = 2;
static const int kCellular = 3;

// PCG-style 4D hash (Jarzynski & Olano 2020). Integer lattice in, so results
// are identical on every GPU -- a seed means the same picture everywhere.
uint4 pcg4d(uint4 v)
{
    v = v * 1664525u + 1013904223u;
    v.x += v.y * v.w; v.y += v.z * v.x; v.z += v.x * v.y; v.w += v.y * v.z;
    v ^= v >> 16u;
    v.x += v.y * v.w; v.y += v.z * v.x; v.z += v.x * v.y; v.w += v.y * v.z;
    return v;
}

// The phase is split so the lattice index along it never passes through a
// float: only the fraction within the current cell is one.
uint4 latticeHash(int2 cell, int dz, uint seed)
{
    return pcg4d(uint4(asuint(cell), asuint(config.w + dz), seed));
}

float toUnit(uint h) { return float(h >> 8) * (1.0 / 16777216.0); }

float3 fade(float3 t) { return t * t * t * (t * (t * 6.0 - 15.0) + 10.0); }

float valueNoise(float2 p, float z, uint seed)
{
    int2 i = int2(floor(p));
    float3 f = float3(p - floor(p), z);
    float3 u = fade(f);
    float v000 = toUnit(latticeHash(i + int2(0, 0), 0, seed).x);
    float v100 = toUnit(latticeHash(i + int2(1, 0), 0, seed).x);
    float v010 = toUnit(latticeHash(i + int2(0, 1), 0, seed).x);
    float v110 = toUnit(latticeHash(i + int2(1, 1), 0, seed).x);
    float v001 = toUnit(latticeHash(i + int2(0, 0), 1, seed).x);
    float v101 = toUnit(latticeHash(i + int2(1, 0), 1, seed).x);
    float v011 = toUnit(latticeHash(i + int2(0, 1), 1, seed).x);
    float v111 = toUnit(latticeHash(i + int2(1, 1), 1, seed).x);
    float z0 = lerp(lerp(v000, v100, u.x), lerp(v010, v110, u.x), u.y);
    float z1 = lerp(lerp(v001, v101, u.x), lerp(v011, v111, u.x), u.y);
    return lerp(z0, z1, u.z);
}

// One of the 12 cube-edge directions (improved Perlin), dotted with the offset.
float gradDot(uint h, float3 d)
{
    h &= 15u;
    float a = (h < 8u) ? d.x : d.y;
    float b = (h < 4u) ? d.y : ((h == 12u || h == 14u) ? d.x : d.z);
    return (((h & 1u) != 0u) ? -a : a) + (((h & 2u) != 0u) ? -b : b);
}

float perlinNoise(float2 p, float z, uint seed)
{
    int2 i = int2(floor(p));
    float3 f = float3(p - floor(p), z);
    float3 u = fade(f);
    float n000 = gradDot(latticeHash(i + int2(0, 0), 0, seed).x, f - float3(0, 0, 0));
    float n100 = gradDot(latticeHash(i + int2(1, 0), 0, seed).x, f - float3(1, 0, 0));
    float n010 = gradDot(latticeHash(i + int2(0, 1), 0, seed).x, f - float3(0, 1, 0));
    float n110 = gradDot(latticeHash(i + int2(1, 1), 0, seed).x, f - float3(1, 1, 0));
    float n001 = gradDot(latticeHash(i + int2(0, 0), 1, seed).x, f - float3(0, 0, 1));
    float n101 = gradDot(latticeHash(i + int2(1, 0), 1, seed).x, f - float3(1, 0, 1));
    float n011 = gradDot(latticeHash(i + int2(0, 1), 1, seed).x, f - float3(0, 1, 1));
    float n111 = gradDot(latticeHash(i + int2(1, 1), 1, seed).x, f - float3(1, 1, 1));
    float z0 = lerp(lerp(n000, n100, u.x), lerp(n010, n110, u.x), u.y);
    float z1 = lerp(lerp(n001, n101, u.x), lerp(n011, n111, u.x), u.y);
    return saturate(0.5 + 0.5 * lerp(z0, z1, u.z));
}

// Distance to the nearest of one point scattered per cell, in 3D so the points
// drift as the phase moves instead of popping.
float cellularNoise(float2 p, float z, uint seed)
{
    int2 i = int2(floor(p));
    float3 f = float3(p - floor(p), z);
    float nearest = 8.0;
    [unroll] for (int dz = -1; dz <= 1; ++dz)
    [unroll] for (int dy = -1; dy <= 1; ++dy)
    [unroll] for (int dx = -1; dx <= 1; ++dx)
    {
        uint4 h = latticeHash(i + int2(dx, dy), dz, seed);
        float3 site = float3(dx, dy, dz) +
                       float3(toUnit(h.x), toUnit(h.y), toUnit(h.z));
        float3 d = site - f;
        nearest = min(nearest, dot(d, d));
    }
    return saturate(sqrt(nearest));
}

float layer(int type, float2 p, float z, uint seed)
{
    if (type == kValue)
        return valueNoise(p, z, seed);
    if (type == kCellular)
        return cellularNoise(p, z, seed);
    return perlinNoise(p, z, seed);
}

float noiseAt(float2 p)
{
    uint seed = asuint(config.z);
    if (config.x == kWhite)
        return toUnit(latticeHash(int2(floor(p)), 0, seed).x);

    // Each octave twice the frequency of the last and `roughness` times its
    // weight, normalised so the sum stays within 0..1. Octaves differ by seed
    // rather than by an offset, so their lattices never line up.
    float sum = 0.0;
    float weight = 1.0;
    float total = 0.0;
    float frequency = 1.0;
    [loop] for (int k = 0; k < config.y; ++k)
    {
        sum += weight * layer(config.x, p * frequency, params.z, seed + uint(k) * 0x9E3779B9u);
        total += weight;
        weight *= params.w;
        frequency *= 2.0;
    }
    return total > 0.0 ? sum / total : 0.0;
}

float4 main(Input input) : SV_Target
{
    // Mixed as signal, so the noise looks the same in either kind of target.
    return phBlendOutput(phColorToTarget(
        lerp(lowColor, highColor, noiseAt(input.texCoord * params.xy))));
}
