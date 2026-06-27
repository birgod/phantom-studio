Texture2D projectorTexture : register(t0, space2);
SamplerState projectorSampler : register(s0, space2);
Texture2D<float> projectorDepthTexture : register(t1, space2);
SamplerState projectorDepthSampler : register(s1, space2);

cbuffer ProjectorBlock : register(b0, space3)
{
    float4 projectorColor;
    float4 projectorParams;
    float4 projectorPosition;
    float4 projectorOcclusion;
};

struct Input
{
    float4 projectorClip : TEXCOORD0;
    float3 worldPosition : TEXCOORD1;
    float3 worldNormal : TEXCOORD2;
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
    float angleFadeStart = projectorParams.z;
    float angleFadeEnd = max(projectorParams.w, angleFadeStart + 0.0001);
    float facing = dot(normalize(input.worldNormal),
        normalize(projectorPosition.xyz - input.worldPosition));
    float angleMask = smoothstep(angleFadeStart, angleFadeEnd, facing);
    if (angleMask <= 0.0)
        discard;

    float sampledDepth = projectorDepthTexture.Sample(projectorDepthSampler, uv);
    if (ndc.z > sampledDepth + projectorOcclusion.x)
        discard;

    float4 color = texColor * projectorColor * intensity;
    color.rgb *= angleMask;
    color.a = texColor.a * projectorColor.a * opacity * angleMask;
    return color;
}
