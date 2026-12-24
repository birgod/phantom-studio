#include "blend2d.hlsli"
// rowX and rowY are from the target's pixels, and how.w is 1 where the target
// holds linear light (PhVectorCanvas2d::Paint).
#include "gradient2d.hlsli"

float4 main(float4 position : SV_Position) : SV_Target
{
    float4 color = phGradientColor(position.xy);
    return float4(signalToHeld(color.rgb, how.w != 0) * color.a, color.a) *
           focal.w;
}
