#ifndef PH_SHADER_GRAPH_HLSLI
#define PH_SHADER_GRAPH_HLSLI

// What the nodes of a shader graph call. Included by the generated shader after
// its MaterialBlock and textures (PhShaderWriter), so both are known here.

// surface.vert.hlsl's outputs.
struct PhGraphInput
{
    float3 position : TEXCOORD0;
    float3 normal : TEXCOORD1;
    float2 uv : TEXCOORD2;
    float4 color : TEXCOORD3;
};

// Where on the surface the pixel is, in world space.
struct PhGraphPoint
{
    float3 position;
    float3 normal; // normalized
    float3 view;   // to the camera, normalized
    float2 uv;
    float4 color; // the vertex's
};

PhGraphPoint phGraphPoint(PhGraphInput input)
{
    PhGraphPoint at;
    at.position = input.position;
    at.normal = normalize(input.normal);
    at.view = normalize(phCamera.xyz - input.position);
    at.uv = input.uv;
    at.color = input.color;
    return at;
}

// Of no direction at all, `otherwise`.
float3 phGraphNormalize(float3 v, float3 otherwise)
{
    float size = dot(v, v);
    return size > 1e-12 ? v / sqrt(size) : otherwise;
}

// A picture is authored for display; a float texture holds linear light already
// (surface.frag.hlsl's baseColorToLinear).
float4 phGraphToLinear(float4 sampled, int slot)
{
    if ((phTextures.y >> slot) & 1)
        return sampled;
    return float4(pow(max(sampled.rgb, 0.0), (float3)2.2), sampled.a);
}

bool phGraphHasTexture(int slot) { return ((phTextures.x >> slot) & 1) != 0; }

// A normal map's normal in world space, on a frame from screen-space
// derivatives: a mesh needs no authored tangents (surface.frag.hlsl's
// surfaceNormal).
float3 phGraphNormalMap(PhGraphPoint at, float2 uv, float3 sampled,
                        float strength)
{
    float3 tangentNormal = sampled * 2.0 - 1.0;
    tangentNormal.xy *= strength;
    float3 Q1 = ddx(at.position);
    float3 Q2 = ddy(at.position);
    float2 st1 = ddx(uv);
    float2 st2 = ddy(uv);
    // The same everywhere on the pixel's surroundings: no direction to lean in.
    float3 T = phGraphNormalize(Q1 * st2.y - Q2 * st1.y, (float3)0.0);
    float3 B = -phGraphNormalize(cross(at.normal, T), (float3)0.0);
    return phGraphNormalize(
        mul(tangentNormal, float3x3(T, B, at.normal)), at.normal);
}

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
