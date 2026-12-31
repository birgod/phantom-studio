// A picture with its bloom over it (PhBloom::apply), for a canvas: both are
// premultiplied, and the light is added as light whatever the picture holds.

#include "dither.hlsli"
#include "glow.hlsli"

Texture2D sourceMap : register(t0, space2);
SamplerState sourceSmp : register(s0, space2);
Texture2D lightMap : register(t1, space2);
SamplerState lightSmp : register(s1, space2);

cbuffer ApplyBlock : register(b0, space3)
{
    float4 lightScale; // rgb: tint x intensity, w: 1 = signal in and
                       // out, 2 = and it is finer than 8 bits
    int4 at;           // xy: from a pixel of the target to the picture's texel;
                       // there is nothing outside of the picture
    float4 part;       // from the uv of the target to that of the light: xy
                       // times it, and zw more
};

struct Input
{
    float2 uv : TEXCOORD0;
    float4 position : SV_Position;
};

float4 main(Input input) : SV_Target
{
    uint2 size;
    sourceMap.GetDimensions(size.x, size.y);
    const int2 texel = (int2)input.position.xy + at.xy;
    const bool isIn = all(texel >= 0) && all(texel < (int2)size);
    float4 source = isIn ? sourceMap.Load(int3(texel, 0)) : 0.0;
    float3 light = lightMap.SampleLevel(lightSmp, input.uv * part.xy + part.zw, 0.0).rgb * lightScale.rgb;
    // What no light reaches stays as it was, to the bit.
    if (max(light.r, max(light.g, light.b)) <= 0.0)
        return source;

    float cover = saturate(source.a);
    float3 color = cover > 0.0 ? source.rgb / cover : source.rgb;
    const bool encoded = lightScale.w > 0.5;
    if (encoded)
        color = pow(max(color, 0.0), 2.2);
    float3 lit = color + light;
    if (encoded) {
        lit = pow(saturate(lit), 1.0 / 2.2);
        light = pow(saturate(light), 1.0 / 2.2);
    }
    float4 result = phLightOver(lit, light, cover);
    result.rgb *= result.a;
    // As it is held, or there would be next to nothing of it where there is
    // light alone; and what it covers goes with it.
    if (encoded && lightScale.w < 1.5)
        result = saturate(result + phDither8(input.position.xy).x);
    return result;
}
