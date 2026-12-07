// The scene's depth buffer as distances: metres along the camera's optical
// axis, what a depth camera measures (PhDepthFrame). 0 where nothing was drawn,
// as a depth camera reports no reading. One texel in, one texel out: the
// target is the depth buffer's size, sampled nearest.

Texture2D depthMap : register(t0, space2);
SamplerState depthSmp : register(s0, space2);

cbuffer DepthBlock : register(b0, space3)
{
    // Rows 2 and 3 of the projection, z and w (as tonemap.frag.hlsl):
    // P22, P23, P32, P33.
    float4 depthToView;
};

struct Input
{
    float2 uv : TEXCOORD0;
};

float main(Input input) : SV_Target
{
    float d = depthMap.SampleLevel(depthSmp, input.uv, 0).r;
    if (d >= 1.0)
        return 0.0;
    // From d * (P32 z + P33) = P22 z + P23; the view looks down -z.
    float z = (depthToView.y - d * depthToView.w) / (d * depthToView.z - depthToView.x);
    return max(-z, 0.0);
}
