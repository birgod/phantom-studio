#version 450

layout(location = 0) in vec3 fragWorldPos;
layout(location = 1) in vec3 fragWorldNormal;
layout(location = 2) in vec2 fragTexCoord;
layout(location = 3) in vec4 fragVertexColor;

// Fragment samplers: set=2 in SDL3 GPU SPIR-V convention
layout(set = 2, binding = 0) uniform sampler2D albedoMap;
layout(set = 2, binding = 1) uniform sampler2D normalMap;
layout(set = 2, binding = 2) uniform sampler2D metallicRoughnessMap;
layout(set = 2, binding = 3) uniform sampler2D aoMap;
layout(set = 2, binding = 4) uniform sampler2D emissiveMap;

// Fragment uniform buffers: set=3 in SDL3 GPU SPIR-V convention
layout(set = 3, binding = 0) uniform MaterialBlock {
    vec4  baseColor;          // rgb=color, a=opacity
    vec4  pbrParams;          // x=metallic, y=roughness, z=ao, w=emissiveStrength
    vec4  cameraPos;          // xyz=camera world pos
    vec4  lightDirIntensity;  // xyz=light direction (normalized), w=intensity
    vec4  lightColor;         // rgb=light color
    ivec4 flags;              // x=useAlbedo, y=useNormal, z=useMetallicRoughness, w=useAO
    vec4  emissiveColor;      // rgb=emissive color
    ivec4 flags2;             // x=useEmissive
};

layout(location = 0) out vec4 outColor;

const float PI = 3.14159265359;

// ── PBR helper functions ──────────────────────────────────────────────────────

float DistributionGGX(vec3 N, vec3 H, float roughness) {
    float a  = roughness * roughness;
    float a2 = a * a;
    float NdotH  = max(dot(N, H), 0.0);
    float NdotH2 = NdotH * NdotH;
    float denom  = (NdotH2 * (a2 - 1.0) + 1.0);
    return a2 / (PI * denom * denom);
}

float GeometrySchlickGGX(float NdotV, float roughness) {
    float r = roughness + 1.0;
    float k = (r * r) / 8.0;
    return NdotV / (NdotV * (1.0 - k) + k);
}

float GeometrySmith(vec3 N, vec3 V, vec3 L, float roughness) {
    float NdotV = max(dot(N, V), 0.0);
    float NdotL = max(dot(N, L), 0.0);
    return GeometrySchlickGGX(NdotV, roughness) *
           GeometrySchlickGGX(NdotL, roughness);
}

vec3 FresnelSchlick(float cosTheta, vec3 F0) {
    return F0 + (1.0 - F0) * pow(clamp(1.0 - cosTheta, 0.0, 1.0), 5.0);
}

// ── Normal mapping ────────────────────────────────────────────────────────────

vec3 getNormal() {
    if (flags.y == 0) return normalize(fragWorldNormal);

    vec3 tangentNormal = texture(normalMap, fragTexCoord).xyz * 2.0 - 1.0;

    vec3 Q1  = dFdx(fragWorldPos);
    vec3 Q2  = dFdy(fragWorldPos);
    vec2 st1 = dFdx(fragTexCoord);
    vec2 st2 = dFdy(fragTexCoord);

    vec3 N   = normalize(fragWorldNormal);
    vec3 T   = normalize(Q1 * st2.t - Q2 * st1.t);
    vec3 B   = -normalize(cross(N, T));
    mat3 TBN = mat3(T, B, N);

    return normalize(TBN * tangentNormal);
}

// ── Main ──────────────────────────────────────────────────────────────────────

void main() {
    // Base color
    vec4 albedoSample = flags.x != 0
        ? texture(albedoMap, fragTexCoord)
        : vec4(1.0);
    vec3 albedo = pow(albedoSample.rgb, vec3(2.2)) * baseColor.rgb * fragVertexColor.rgb;

    // Metallic / roughness
    float metallic  = pbrParams.x;
    float roughness = pbrParams.y;
    if (flags.z != 0) {
        vec4 mr = texture(metallicRoughnessMap, fragTexCoord);
        metallic  = mr.b * metallic;
        roughness = mr.g * roughness;
    }
    roughness = clamp(roughness, 0.04, 1.0);

    // AO
    float ao = pbrParams.z;
    if (flags.w != 0)
        ao *= texture(aoMap, fragTexCoord).r;

    vec3 N = getNormal();
    vec3 V = normalize(cameraPos.xyz - fragWorldPos);

    vec3 F0 = mix(vec3(0.04), albedo, metallic);

    // Primary directional light
    vec3 Lo = vec3(0.0);
    {
        vec3 L = normalize(-lightDirIntensity.xyz);
        vec3 H = normalize(V + L);
        float intensity = lightDirIntensity.w;
        vec3 radiance = lightColor.rgb * intensity;

        float NDF = DistributionGGX(N, H, roughness);
        float G   = GeometrySmith(N, V, L, roughness);
        vec3  F   = FresnelSchlick(max(dot(H, V), 0.0), F0);

        vec3  kS = F;
        vec3  kD = (vec3(1.0) - kS) * (1.0 - metallic);

        float NdotL = max(dot(N, L), 0.0);
        vec3 numerator    = NDF * G * F;
        float denominator = 4.0 * max(dot(N, V), 0.0) * NdotL + 0.0001;
        vec3 specular     = numerator / denominator;

        Lo += (kD * albedo / PI + specular) * radiance * NdotL;
    }

    // Fill light (opposite hemisphere, 20% intensity, no specular)
    {
        vec3 L = normalize(lightDirIntensity.xyz);
        float NdotL = max(dot(N, L), 0.0);
        Lo += albedo / PI * lightColor.rgb * (lightDirIntensity.w * 0.2) * NdotL;
    }

    // Ambient (image-based approximation)
    vec3 ambient = vec3(0.08) * albedo * ao;

    // Emissive
    vec3 emissive = vec3(0.0);
    if (flags2.x != 0)
        emissive = texture(emissiveMap, fragTexCoord).rgb * emissiveColor.rgb
                   * pbrParams.w;
    else
        emissive = emissiveColor.rgb * pbrParams.w;

    vec3 color = ambient + Lo + emissive;

    // Tone mapping (Reinhard) + gamma correction
    color = color / (color + vec3(1.0));
    color = pow(color, vec3(1.0 / 2.2));

    outColor = vec4(color, baseColor.a);
}
