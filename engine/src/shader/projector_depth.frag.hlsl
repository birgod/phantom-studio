#ifdef PH_CUTOUT
// A surface whose alpha cuts holes (hair cards, leaves): where its texture's
// alpha, times its own, falls below the cutoff, nothing is in the way.
Texture2D alphaMap : register(t0, space2);
SamplerState alphaSampler : register(s0, space2);

cbuffer CutoutBlock : register(b0, space3)
{
    float4 uvAxes; // PhUvPlacement's
    float4 cutout; // xy=its offset, z=cutoff, w=alpha
};

float4 main(float4 position : SV_Position, float2 uv : TEXCOORD0) : SV_Target
{
    const float2 at =
        float2(dot(uvAxes.xy, uv), dot(uvAxes.zw, uv)) + cutout.xy;
    const float alpha = alphaMap.Sample(alphaSampler, at).a * cutout.w;
    if (alpha < cutout.z)
        discard;
    return (float4)1.0;
}
#else
float4 main() : SV_Target
{
    return (float4)1.0;
}
#endif
