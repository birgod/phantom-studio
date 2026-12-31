// A frame of a movie as the mean of several pictures (PhMovieRender):
//   PH_ADD  one more of them, `share` of the frame, to those before it
//   without, what they come to, as the signal the movie has
// The sum is linear light times coverage. A movie has its signal times
// coverage, so that is taken out before and put in again after.
#include "colorspace.hlsli"
#include "dither.hlsli"

Texture2D sumMap : register(t0, space2);
SamplerState sumSmp : register(s0, space2);
#ifdef PH_ADD
Texture2D signalMap : register(t1, space2);
SamplerState signalSmp : register(s1, space2);
#endif

cbuffer Block : register(b0, space3)
{
    int4 color;    // x=transfer, y=primaries, z=1 the coverage counts, w=1 this
                   // is the first
    float4 shares; // x=share, y=1 the movie has steps of 8 bits
};

float4 main(float2 uv : TEXCOORD0, float4 position : SV_Position) : SV_Target
{
    const int3 here = int3(int2(position.xy), 0);
    const float4 sum = sumMap.Load(here);
#ifdef PH_ADD
    const float4 signal = signalMap.Load(here);
    const float cover = color.z != 0 ? saturate(signal.a) : 1.0;
    const float3 whole = cover > 0.0 ? signal.rgb / cover : (float3)0.0;
    const float4 light =
        float4(signalToLinear(whole, color.x, color.y) * cover, cover) * shares.x;
    return color.w != 0 ? light : sum + light;
#else
    if (sum.a <= 0.0)
        return (float4)0.0;
    const float4 mean =
        float4(linearToSignal(sum.rgb / sum.a, color.x, color.y) * sum.a, sum.a);
    // The mean is finer than its pictures were. Where they were alike it is what
    // they were.
    return shares.y > 0.5 ? phLightTo8(mean, position.xy) : mean;
#endif
}
