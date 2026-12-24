#include "blend2d.hlsli"

// A linear gradient goes along x from 0 to 1, a radial one from a circle in it
// to the one of radius 1 round the origin (PhVectorCanvas2d::Paint).
cbuffer PaintBlock : register(b0, space3)
{
    float4 rowX;  // from the target's pixels to the gradient's places
    float4 rowY;
    float4 focal; // its middle and radius; w: the opacity
    int4 how;     // x: 1 where it is radial, y: 0 held, 1 to and fro, 2 again
                  // and again, z: how many colours, w: 1 where the target
                  // holds linear light
    float4 at[8]; // where they are, four to each
    float4 colors[32]; // straight, a signal
};

float whereOf(int i)
{
    return at[i >> 2][i & 3];
}

float4 main(float4 position : SV_Position) : SV_Target
{
    float3 pixel = float3(position.xy, 1.0);
    float2 place = float2(dot(rowX.xyz, pixel), dot(rowY.xyz, pixel));
    float along = place.x;
    if (how.x != 0)
    {
        // The largest circle through here of those between the two.
        float2 out_ = place - focal.xy;
        float grows = 1.0 - focal.z;
        float a = dot(focal.xy, focal.xy) - grows * grows;
        float b = dot(out_, -focal.xy) + focal.z * grows;
        float c = dot(out_, out_) - focal.z * focal.z;
        along = abs(a) < 1e-6
                    ? (abs(b) < 1e-12 ? 0.0 : c / (2.0 * b))
                    : (b - sqrt(max(b * b - a * c, 0.0))) / a;
    }
    if (how.y == 1)
        along = 1.0 - abs(along - 2.0 * floor(along * 0.5) - 1.0);
    else if (how.y == 2)
        along = frac(along);

    float4 color = colors[0];
    for (int i = 1; i < how.z; ++i)
    {
        float from = whereOf(i - 1);
        color = lerp(color, colors[i],
                     saturate((along - from) / max(whereOf(i) - from, 1e-6)));
    }
    color.a = saturate(color.a);
    return float4(signalToHeld(color.rgb, how.w != 0) * color.a, color.a) *
           focal.w;
}
