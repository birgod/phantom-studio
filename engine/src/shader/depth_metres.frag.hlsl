// A depth buffer as distances: metres along the camera's optical axis, what a
// depth camera measures (PhDepthFrame). 0 where nothing was drawn, as a depth
// camera reports no reading. One texel in, one texel out.

Texture2D depthMap : register(t0, space2);
SamplerState depthSmp : register(s0, space2);

cbuffer DepthBlock : register(b0, space3)
{
    // PhSceneDepth.cpp works it out from the view's matrix.
    float4 toMetres;
};

// ⚠️ With the uv it does not read: Direct3D links the stages by place.
struct Input
{
    float2 uv : TEXCOORD0;
    float4 position : SV_Position;
};

float main(Input input) : SV_Target
{
    const float d = depthMap.Load(int3(input.position.xy, 0)).r;
    if (d >= 1.0)
        return 0.0;
    return max((d * toMetres.w - toMetres.y) / (d * toMetres.z - toMetres.x), 0.0);
}
