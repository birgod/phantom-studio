// A picture that is RGB already, but whose signal has a light curve (a movie in
// a camera's log): into the light it stands for, as the YUV resolves do it.

#define PH_CURVE_TEXTURE t1
#define PH_CURVE_SAMPLER s1
#include "yuv_resolve.hlsli"

Texture2D pictureMap : register(t0, space2);
SamplerState pictureSmp : register(s0, space2);

struct Input
{
    float2 uv : TEXCOORD0;
};

float4 main(Input input) : SV_Target
{
    const float4 picture = pictureMap.Sample(pictureSmp, input.uv);
    return float4(resolveOutput(picture.rgb).rgb, picture.a);
}
