Texture2D albedoMap : register(t0, space2);
SamplerState albedoSmp : register(s0, space2);
Texture2D normalMap : register(t1, space2);
SamplerState normalSmp : register(s1, space2);
Texture2D metallicRoughnessMap : register(t2, space2);
SamplerState metallicRoughnessSmp : register(s2, space2);
Texture2D aoMap : register(t3, space2);
SamplerState aoSmp : register(s3, space2);
Texture2D emissiveMap : register(t4, space2);
SamplerState emissiveSmp : register(s4, space2);

cbuffer MaterialBlock : register(b0, space3)
{
    float4 baseColor;         // rgb=color, a=opacity
    float4 pbrParams;         // x=metallic, y=roughness, z=ao, w=emissiveStrength
    float4 cameraPos;         // xyz=camera world pos
    float4 lightDirIntensity; // xyz=light direction (normalized), w=intensity
    float4 lightColor;        // rgb=light color
    int4 flags;               // x=useAlbedo, y=useNormal, z=useMetallicRoughness, w=useAO
    float4 emissiveColor;     // rgb=emissive color
    int4 flags2;              // x=useEmissive
    float4 uvScaleOffset;     // xy=scale, zw=offset
};

struct Input
{
    float3 worldPos : TEXCOORD0;
    float3 worldNormal : TEXCOORD1;
    float2 texCoord : TEXCOORD2;
    float4 vertexColor : TEXCOORD3;
};

static const float PI = 3.14159265359;

// ── PBR helper functions ──────────────────────────────────────────────────────

float DistributionGGX(float3 N, float3 H, float roughness)
{
    float a = roughness * roughness;
    float a2 = a * a;
    float NdotH = max(dot(N, H), 0.0);
    float NdotH2 = NdotH * NdotH;
    float denom = (NdotH2 * (a2 - 1.0) + 1.0);
    return a2 / (PI * denom * denom);
}

float GeometrySchlickGGX(float NdotV, float roughness)
{
    float r = roughness + 1.0;
    float k = (r * r) / 8.0;
    return NdotV / (NdotV * (1.0 - k) + k);
}

float GeometrySmith(float3 N, float3 V, float3 L, float roughness)
{
    float NdotV = max(dot(N, V), 0.0);
    float NdotL = max(dot(N, L), 0.0);
    return GeometrySchlickGGX(NdotV, roughness) *
           GeometrySchlickGGX(NdotL, roughness);
}

float3 FresnelSchlick(float cosTheta, float3 F0)
{
    return F0 + ((float3)1.0 - F0) * pow(clamp(1.0 - cosTheta, 0.0, 1.0), 5.0);
}

// ── Normal mapping ────────────────────────────────────────────────────────────

float3 getNormal(Input input)
{
    if (flags.y == 0) return normalize(input.worldNormal);

    float2 uv = input.texCoord * uvScaleOffset.xy + uvScaleOffset.zw;
    float3 tangentNormal = normalMap.Sample(normalSmp, uv).xyz * 2.0 - 1.0;

    float3 Q1 = ddx(input.worldPos);
    float3 Q2 = ddy(input.worldPos);
    float2 st1 = ddx(uv);
    float2 st2 = ddy(uv);

    float3 N = normalize(input.worldNormal);
    float3 T = normalize(Q1 * st2.y - Q2 * st1.y);
    float3 B = -normalize(cross(N, T));
    // GLSL mat3(T,B,N) has columns T,B,N; HLSL float3x3(T,B,N) has rows T,B,N,
    // so mul(tangentNormal, TBN) reproduces GLSL's TBN * tangentNormal.
    float3x3 TBN = float3x3(T, B, N);
    return normalize(mul(tangentNormal, TBN));
}

// ── Main ──────────────────────────────────────────────────────────────────────

float4 main(Input input) : SV_Target
{
    float2 uv = input.texCoord * uvScaleOffset.xy + uvScaleOffset.zw;
    float4 albedoSample = (flags.x != 0)
        ? albedoMap.Sample(albedoSmp, uv)
        : (float4)1.0;
    float3 albedo = pow(albedoSample.rgb, (float3)2.2) * baseColor.rgb * input.vertexColor.rgb;

    float metallic = pbrParams.x;
    float roughness = pbrParams.y;
    if (flags.z != 0)
    {
        float4 mr = metallicRoughnessMap.Sample(metallicRoughnessSmp, uv);
        metallic = mr.b * metallic;
        roughness = mr.g * roughness;
    }
    roughness = clamp(roughness, 0.04, 1.0);

    float ao = pbrParams.z;
    if (flags.w != 0)
        ao *= aoMap.Sample(aoSmp, uv).r;

    float3 N = getNormal(input);
    float3 V = normalize(cameraPos.xyz - input.worldPos);

    float3 F0 = lerp((float3)0.04, albedo, metallic);

    // Primary directional light
    float3 Lo = (float3)0.0;
    {
        float3 L = normalize(-lightDirIntensity.xyz);
        float3 H = normalize(V + L);
        float intensity = lightDirIntensity.w;
        float3 radiance = lightColor.rgb * intensity;

        float NDF = DistributionGGX(N, H, roughness);
        float G = GeometrySmith(N, V, L, roughness);
        float3 F = FresnelSchlick(max(dot(H, V), 0.0), F0);

        float3 kS = F;
        float3 kD = ((float3)1.0 - kS) * (1.0 - metallic);

        float NdotL = max(dot(N, L), 0.0);
        float3 numerator = NDF * G * F;
        float denominator = 4.0 * max(dot(N, V), 0.0) * NdotL + 0.0001;
        float3 specular = numerator / denominator;

        Lo += (kD * albedo / PI + specular) * radiance * NdotL;
    }

    // Fill light (opposite hemisphere, 20% intensity, no specular)
    {
        float3 L = normalize(lightDirIntensity.xyz);
        float NdotL = max(dot(N, L), 0.0);
        Lo += albedo / PI * lightColor.rgb * (lightDirIntensity.w * 0.2) * NdotL;
    }

    // Ambient (image-based approximation)
    float3 ambient = (float3)0.08 * albedo * ao;

    // Emissive
    float3 emissive;
    if (flags2.x != 0)
        emissive = emissiveMap.Sample(emissiveSmp, uv).rgb * emissiveColor.rgb
                   * pbrParams.w;
    else
        emissive = emissiveColor.rgb * pbrParams.w;

    float3 color = ambient + Lo + emissive;

    // Tone mapping (Reinhard) + gamma correction
    color = color / (color + (float3)1.0);
    color = pow(color, (float3)(1.0 / 2.2));

    return float4(color, baseColor.a);
}
