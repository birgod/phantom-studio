// The surroundings as an equirectangular map of light, each texel all the light
// that comes from its piece of the sky.
//
// What lights a scene can be a few pixels of a large picture: the sun in an HDR
// photograph. The convolutions after this one read the map at far fewer places
// than such a picture has pixels, and would meet them or not by chance. Here
// every pixel is counted, once; from here on nothing is lost.
//
// Run twice: from the picture, whatever its layout, and from that map into a
// smaller one.

#include "environment.hlsli"

Texture2D sourceMap : register(t0, space2);
SamplerState sourceSmp : register(s0, space2);

cbuffer EnvBlock : register(b0, space3)
{
    float4 params; // x=layout, y=samples a texel each way, zw=size of a texel
    float4 source; // x=1 when the source holds linear light already
};

struct Input
{
    float2 uv : TEXCOORD0;
};

float4 main(Input input) : SV_Target
{
    int layout = (int)params.x;
    int count = (int)params.y;

    float3 light = (float3)0.0;
    float weight = 0.0;
    for (int y = 0; y < count; ++y)
    {
        float v = input.uv.y + ((y + 0.5) / count - 0.5) * params.w;
        // As much sky as a row at this height stands for.
        float sky = sin(v * PH_ENV_PI);
        for (int x = 0; x < count; ++x)
        {
            float u = input.uv.x + ((x + 0.5) / count - 0.5) * params.z;
            float2 uv = phEnvDirectionToUv(
                phEnvEquirectangularDirection(float2(u, v)), layout, sourceMap);
            // Linear light, a picture for display decoded into it: averaging
            // display-encoded values would weight the bright parts wrongly and
            // come out too dark.
            float3 sampled = max(sourceMap.SampleLevel(sourceSmp, uv, 0).rgb, 0.0);
            light += (source.x > 0.5 ? sampled : pow(sampled, (float3)2.2)) * sky;
            weight += sky;
        }
    }
    return float4(light / max(weight, 1e-6), 1.0);
}
