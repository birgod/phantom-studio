// Selection outline composite: draws a uniform-width ring just outside the
// silhouette stored in the coverage mask. Pixels inside the silhouette, or far
// from it, are discarded so only the outline blends onto the scene color.
Texture2D maskTex : register(t0, space2);
SamplerState maskSmp : register(s0, space2);

cbuffer OutlineBlock : register(b0, space3)
{
    float4 outlineColor;
    float2 texelSize; // (1/width, 1/height)
    float thickness;  // outline radius in pixels
    float _pad;
};

struct Input
{
    float2 uv : TEXCOORD0;
};

static const int MAX_R = 4;

float4 main(Input input) : SV_Target
{
    // Inside the silhouette: no outline (the ring sits outside the shape).
    if (maskTex.Sample(maskSmp, input.uv).r > 0.5)
        discard;

    float t2 = thickness * thickness;
    float coverage = 0.0;
    [unroll] for (int y = -MAX_R; y <= MAX_R; ++y)
    {
        [unroll] for (int x = -MAX_R; x <= MAX_R; ++x)
        {
            float2 d = float2(x, y);
            if (dot(d, d) > t2)
                continue;
            float2 uv = input.uv + d * texelSize;
            coverage = max(coverage, maskTex.Sample(maskSmp, uv).r);
        }
    }

    if (coverage < 0.5)
        discard;

    return float4(outlineColor.rgb, outlineColor.a);
}
