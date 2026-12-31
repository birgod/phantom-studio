#include "blend2d.hlsli"
#include "dither.hlsli"
// rowX and rowY are from the target's pixels (PhVectorCanvas2d::Paint), and how.w
// is 1 where that holds linear light, and 2 where the blend takes the colour
// straight: only times how opaque it is does what is finer than 8 bits get to
// where a GPU rounds.
#include "gradient2d.hlsli"

float4 main(float4 position : SV_Position) : SV_Target
{
    float4 color = phGradientColor(position.xy);
    color.a *= focal.w;
    if (how.w == 2)
        return phDitheredTo8(color, position.xy);
    color.rgb = signalToHeld(color.rgb, how.w != 0) * color.a;
    return how.w != 0 ? color : phLightTo8(color, position.xy);
}
