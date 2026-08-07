// Exposure, tone mapping and display encoding, applied once to the whole HDR
// scene colour. Every lit material used to do its own Reinhard + gamma, which
// meant two surfaces could not agree on what "bright" was and no highlight
// could ever exceed one.

Texture2D sourceMap : register(t0, space2);
SamplerState sourceSmp : register(s0, space2);

cbuffer ToneMapBlock : register(b0, space3)
{
    float4 params; // x=exposure, y=mode
};

#define PH_TONEMAP_NONE 0
#define PH_TONEMAP_REINHARD 1
#define PH_TONEMAP_ACES 2

struct Input
{
    float2 uv : TEXCOORD0;
};

// Narkowicz's fit to the ACES filmic curve. Cheap, and it rolls highlights off
// towards white instead of desaturating them the way Reinhard does.
float3 toneMapACES(float3 x)
{
    const float a = 2.51;
    const float b = 0.03;
    const float c = 2.43;
    const float d = 0.59;
    const float e = 0.14;
    return saturate((x * (a * x + b)) / (x * (c * x + d) + e));
}

float4 main(Input input) : SV_Target
{
    float4 source = sourceMap.Sample(sourceSmp, input.uv);
    float3 color = source.rgb * params.x;

    int mode = (int)params.y;
    if (mode == PH_TONEMAP_REINHARD)
        color = color / (color + (float3)1.0);
    else if (mode == PH_TONEMAP_ACES)
        color = toneMapACES(color);
    else
        color = saturate(color);

    // Display encoding. Matches the 2.2 the material shaders use to decode
    // base colour textures, so an unlit surface round-trips exactly when tone
    // mapping is off.
    color = pow(color, (float3)(1.0 / 2.2));
    return float4(color, source.a);
}
