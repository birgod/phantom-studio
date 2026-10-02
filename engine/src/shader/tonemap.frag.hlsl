// Exposure, tone mapping and display encoding, applied once to the whole HDR
// scene colour. Every lit material used to do its own Reinhard + gamma, which
// meant two surfaces could not agree on what "bright" was and no highlight
// could ever exceed one.

Texture2D sourceMap : register(t0, space2);
SamplerState sourceSmp : register(s0, space2);

// Alpha: the scene is drawn premultiplied -- cleared to a premultiplied colour,
// blended with a premultiplied over -- and the image leaves the chain straight,
// as every texture a layer shows is. So the colour is un-premultiplied before
// it is tone mapped: the curve is for a surface's colour, not for how much of
// the pixel it covers. Feeding FXAA (z=1), the result is premultiplied again,
// because that is what filtering across an edge needs; FXAA undoes it.
cbuffer ToneMapBlock : register(b0, space3)
{
    float4 params; // x=exposure, y=mode, z=premultiplied output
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
    // Only partial coverage is divided out. Nothing covers a pixel with no
    // alpha, and whatever light is in it -- something additive over nothing --
    // has no straight colour to be; alpha past one is additive blending piling
    // up, and the pixel is simply covered.
    float3 color = source.a > 0.0 && source.a < 1.0 ? source.rgb / source.a : source.rgb;
    color *= params.x;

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
    float alpha = saturate(source.a);
    return params.z > 0.5 ? float4(color * alpha, alpha) : float4(color, alpha);
}
