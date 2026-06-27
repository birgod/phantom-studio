Texture2D projectorTexture : register(t0, space2);
SamplerState projectorSampler : register(s0, space2);

cbuffer ProjectorBlock : register(b0, space3)
{
    float4 projectorColor;
    float4 projectorParams;
};

struct Input
{
    float4 projectorClip : TEXCOORD0;
};

float4 main(Input input) : SV_Target
{
    if (input.projectorClip.w <= 0.0)
        discard;

    float3 ndc = input.projectorClip.xyz / input.projectorClip.w;
    if (ndc.x < -1.0 || ndc.x > 1.0 || ndc.y < -1.0 || ndc.y > 1.0 ||
        ndc.z < 0.0 || ndc.z > 1.0)
        discard;

    float2 uv = float2(ndc.x * 0.5 + 0.5, 0.5 - ndc.y * 0.5);
    float4 texColor = projectorTexture.Sample(projectorSampler, uv);
    float intensity = projectorParams.x;
    float opacity = projectorParams.y;
    float4 color = texColor * projectorColor * intensity;
    color.a = texColor.a * projectorColor.a * opacity;
    return color;
}
