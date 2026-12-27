// Selection outline: writes the silhouette of selected meshes into a coverage
// mask, as many at once as are of the same shape. Only the position attribute
// is consumed.
#define PH_MAX_INSTANCES 32 // PhOutlineRenderer.cpp

cbuffer TransformBlock : register(b0, space1)
{
    float4x4 viewProjection;
    float4x4 models[PH_MAX_INSTANCES];
};

struct Input
{
    float3 position : TEXCOORD0;
    uint instanceId : SV_InstanceID;
};

struct Output
{
    float4 position : SV_Position;
};

Output main(Input input)
{
    Output output;
    output.position = mul(viewProjection,
                          mul(models[input.instanceId], float4(input.position, 1.0)));
    return output;
}
