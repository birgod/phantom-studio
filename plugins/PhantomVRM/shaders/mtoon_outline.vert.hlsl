// MToon's outline: the mesh pushed out along its normals -- by a width in
// metres, or of the screen's height -- and drawn with its front faces culled,
// so only the rim of the push shows around the surface. The surface vertex
// stage's outputs, for mtoon.frag's outline variant. Built twice: once plain,
// once with PH_INSTANCED for the batched path.

#ifdef PH_INSTANCED
#define PH_MAX_INSTANCES 32
cbuffer TransformBlock : register(b0, space1)
{
    float4x4 viewProjection;
    float4x4 models[PH_MAX_INSTANCES];
};
#else
cbuffer TransformBlock : register(b0, space1)
{
    float4x4 mvp;
    float4x4 model;
};
#endif

// Must match OutlineBlock in PhVrmMToonOutlineMaterial3dResource.cpp.
cbuffer OutlineBlock : register(b1, space1)
{
    float4x4 outlineViewProjection;
    float4 outline;     // x=mode (1 world, 2 screen), y=width, z=width map
    float4 uvTransform; // xy=scale, zw=offset
};

// How wide the outline is, read per vertex.
Texture2D outlineWidthMap : register(t0, space0);
SamplerState outlineWidthSmp : register(s0, space0);

struct Input
{
    float3 position : TEXCOORD0;
    float3 normal : TEXCOORD1;
    float4 color : TEXCOORD2;
    float2 texCoord : TEXCOORD3;
#ifdef PH_INSTANCED
    uint instanceId : SV_InstanceID;
#endif
};

struct Output
{
    float3 worldPos : TEXCOORD0;
    float3 worldNormal : TEXCOORD1;
    float2 texCoord : TEXCOORD2;
    float4 vertexColor : TEXCOORD3;
    float4 position : SV_Position;
};

Output main(Input input)
{
    Output output;
#ifdef PH_INSTANCED
    float4x4 model = models[input.instanceId];
#endif
    float3x3 m3 = (float3x3)model;
    float3 c0 = mul(m3, float3(1.0, 0.0, 0.0));
    float3 c1 = mul(m3, float3(0.0, 1.0, 0.0));
    float3 c2 = mul(m3, float3(0.0, 0.0, 1.0));
    float3 worldN = normalize(cross(c1, c2) * input.normal.x +
                              cross(c2, c0) * input.normal.y +
                              cross(c0, c1) * input.normal.z);

    float2 uv = input.texCoord * uvTransform.xy + uvTransform.zw;
    float width = outline.y;
    if (outline.z > 0.5)
        width *= outlineWidthMap.SampleLevel(outlineWidthSmp, uv, 0).g;

    float4 worldPos = mul(model, float4(input.position, 1.0));
    float4 clip;
    if (outline.x < 1.5)
    {
        worldPos.xyz += worldN * width;
        clip = mul(outlineViewProjection, worldPos);
    }
    else
    {
        // A fraction of the screen's height whatever the distance: pushed
        // in clip space, where a step of w is the whole height.
        clip = mul(outlineViewProjection, worldPos);
        float2 pushed = mul(outlineViewProjection, float4(worldN, 0.0)).xy;
        if (dot(pushed, pushed) > 1e-12)
            clip.xy += normalize(pushed) * width * clip.w * 2.0;
    }

    output.worldPos = worldPos.xyz;
    output.worldNormal = worldN;
    output.texCoord = input.texCoord;
    output.vertexColor = input.color;
    output.position = clip;
    return output;
}
