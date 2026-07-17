static const int MAX_PROJECTORS = 4;

Texture2D projectorTexture[MAX_PROJECTORS] : register(t0, space2);
SamplerState projectorSampler[MAX_PROJECTORS] : register(s0, space2);
Texture2D<float> projectorDepthTexture[MAX_PROJECTORS] : register(t4, space2);
SamplerState projectorDepthSampler[MAX_PROJECTORS] : register(s4, space2);

struct Projector
{
    float4 color;
    float4 params;
    float4 position;
    float4 occlusion;
};

cbuffer ProjectorBlock : register(b0, space3)
{
    Projector projectors[MAX_PROJECTORS];
    int4 projectorCount;
};

struct Input
{
    float4 projectorClip[MAX_PROJECTORS] : TEXCOORD0;
    float3 worldPosition : TEXCOORD4;
    float3 worldNormal : TEXCOORD5;
};

// Straight (non-premultiplied) contribution of one projector. Alpha is 0 where
// the pixel is outside the frustum, faces away from it, or is occluded.
float4 projectorContribution(Projector projector, float4 clip,
    float3 worldPosition, float3 worldNormal,
    Texture2D tex, SamplerState smp,
    Texture2D<float> depthTex, SamplerState depthSmp)
{
    if (clip.w <= 0.0)
        return 0.0;

    float3 ndc = clip.xyz / clip.w;
    if (ndc.x < -1.0 || ndc.x > 1.0 || ndc.y < -1.0 || ndc.y > 1.0 ||
        ndc.z < 0.0 || ndc.z > 1.0)
        return 0.0;

    float2 uv = float2(ndc.x * 0.5 + 0.5, 0.5 - ndc.y * 0.5);
    float4 texColor = tex.Sample(smp, uv);
    float intensity = projector.params.x;
    float opacity = projector.params.y;
    float angleFadeStart = projector.params.z;
    float angleFadeEnd = max(projector.params.w, angleFadeStart + 0.0001);
    float facing = dot(normalize(worldNormal),
        normalize(projector.position.xyz - worldPosition));
    float angleMask = smoothstep(angleFadeStart, angleFadeEnd, facing);
    if (angleMask <= 0.0)
        return 0.0;

    float sampledDepth = depthTex.Sample(depthSmp, uv);
    if (ndc.z > sampledDepth + projector.occlusion.x)
        return 0.0;

    float4 color = texColor * projector.color * intensity;
    color.rgb *= angleMask;
    color.a = texColor.a * projector.color.a * opacity * angleMask;
    return color;
}

// Each projector used to be its own src-alpha blended draw, so the target
// accumulated D <- C.rgb*C.a + D*(1-C.a) once per projector, in order. Folding
// that chain gives D_final = P + D_initial * T, where P is the premultiplied
// color accumulated in the same order and T = prod(1-C.a). This pass emits
// (P, 1-T) and the pipeline composites it with One / OneMinusSrcAlpha, which
// reproduces the chain exactly.
float4 main(Input input) : SV_Target
{
    float3 accumulated = 0.0;
    float transmittance = 1.0;

    [unroll]
    for (int i = 0; i < MAX_PROJECTORS; ++i)
    {
        if (i >= projectorCount.x)
            break;

        float4 c = projectorContribution(
            projectors[i], input.projectorClip[i],
            input.worldPosition, input.worldNormal,
            projectorTexture[i], projectorSampler[i],
            projectorDepthTexture[i], projectorDepthSampler[i]);

        accumulated = c.rgb * c.a + accumulated * (1.0 - c.a);
        transmittance *= 1.0 - c.a;
    }

    float alpha = 1.0 - transmittance;
    if (alpha <= 0.0)
        discard;

    return float4(accumulated, alpha);
}
