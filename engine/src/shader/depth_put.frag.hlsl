// Over the part of a depth map the scissor leaves (PhLightMapBaker): another of
// the same size, texel for texel, or, with PH_WIPE, nothing. With PH_STRETCH
// (phStretchDepth) all of one of another size.

#ifndef PH_WIPE
Texture2D depthMap : register(t0, space2);
SamplerState depthSmp : register(s0, space2);
#endif

// ⚠️ With the uv even where it is not read: Direct3D links the stages by place.
struct Input
{
    float2 uv : TEXCOORD0;
    float4 position : SV_Position;
};

struct Output
{
    float4 color : SV_Target;
    float depth : SV_Depth;
};

Output main(Input input)
{
    Output output;
    output.color = (float4)1.0;
#ifdef PH_WIPE
    output.depth = 1.0;
#elif defined(PH_STRETCH)
    output.depth = depthMap.SampleLevel(depthSmp, input.uv, 0.0).r;
#else
    output.depth = depthMap.Load(int3(input.position.xy, 0)).r;
#endif
    return output;
}
