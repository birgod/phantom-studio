#include "blend2d.hlsli"
#include "dither.hlsli"
// rowX and rowY are from the target's pixels (PhVectorCanvas2d::Paint). how.w: 1
// where that holds linear light, plus 2 where the blend takes the colour
// straight -- only times how opaque it is does what is finer than 8 bits get to
// where a GPU rounds -- plus 4 where the target has 8 bits.
#include "gradient2d.hlsli"

float4 main(float4 position : SV_Position) : SV_Target
{
    float4 color = phGradientColor(position.xy);
    color.a *= focal.w;
    const bool dithers = (how.w & 4) != 0;
    if ((how.w & 2) != 0)
        return dithers ? phDitheredTo8(color, position.xy) : color;
    color.rgb = signalToHeld(color.rgb, (how.w & 1) != 0) * color.a;
    return dithers ? phLightTo8(color, position.xy) : color;
}
