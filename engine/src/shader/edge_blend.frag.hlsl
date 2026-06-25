Texture2D colorMap : register(t0, space2);
SamplerState colorSmp : register(s0, space2);

cbuffer BlendBlock : register(b0, space3)
{
    float4 widths; // L, R, T, B blend widths (normalized; 0 = off)
    float4 gammas; // L, R, T, B ramp gammas
};

struct Input
{
    float2 texCoord : TEXCOORD0;
    float2 blendCoord : TEXCOORD1;
};

// Intensity ramp from a single edge. `dist` is the distance from the outer edge
// (0 at the edge, 1 at `width` inward). A symmetric S-gain is used instead of a
// bare pow so that: (a) the slope is zero at both ends -> no Mach-band line at
// the blend boundary, and (b) f(t) + f(1-t) == 1, so two overlapping projectors
// (one ramping t, the other 1-t) sum to a uniform brightness with no seam.
float edgeFactor(float dist, float width, float gamma)
{
    if (width <= 0.0)
        return 1.0;
    float t = saturate(dist / width);
    return (t < 0.5) ? 0.5 * pow(2.0 * t, gamma)
                     : 1.0 - 0.5 * pow(2.0 * (1.0 - t), gamma);
}

float4 main(Input input) : SV_Target
{
    float4 texColor = colorMap.Sample(colorSmp, input.texCoord);

    float fl = edgeFactor(input.blendCoord.x, widths.x, gammas.x);
    float fr = edgeFactor(1.0 - input.blendCoord.x, widths.y, gammas.y);
    float ft = edgeFactor(input.blendCoord.y, widths.z, gammas.z);
    float fb = edgeFactor(1.0 - input.blendCoord.y, widths.w, gammas.w);
    float factor = fl * fr * ft * fb;

    return float4(texColor.rgb * factor, texColor.a);
}
