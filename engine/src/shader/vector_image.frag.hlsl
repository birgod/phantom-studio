// Fills with a picture, a premultiplied signal (PhVectorCanvas2d::Paint::image).
#include "blend2d.hlsli"

Texture2D image : register(t0, space2);
SamplerState imageSampler : register(s0, space2);

cbuffer PaintBlock : register(b0, space3)
{
    float4 rowX; // from the target's pixels to the picture, 0 to 1; w: 1 where
                 // the target holds linear light
    float4 rowY; // w: the opacity
};

float4 main(float4 position : SV_Position) : SV_Target
{
    float3 pixel = float3(position.xy, 1.0);
    float2 place = float2(dot(rowX.xyz, pixel), dot(rowY.xyz, pixel));
    float4 color = image.Sample(imageSampler, place);
    if (rowX.w > 0.0 && color.a > 0.0)
        color.rgb = signalToHeld(color.rgb / color.a, true) * color.a;
    return color * rowY.w;
}
