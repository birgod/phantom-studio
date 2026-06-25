// Filled polygon shape (a drawn surface/mask). Position is the tessellated
// shape geometry in node-local space; alpha is the per-vertex feather (1 in the
// solid interior, ramping to 0 across the soft edge skirt).
cbuffer TransformBlock : register(b0, space1)
{
    float4x4 mvp;
};

struct Input
{
    float2 position : TEXCOORD0;
    float alpha : TEXCOORD1;
};

struct Output
{
    float alpha : TEXCOORD0;
    float4 position : SV_Position;
};

Output main(Input input)
{
    Output output;
    output.alpha = input.alpha;
    output.position = mul(mvp, float4(input.position, 0.0, 1.0));
    return output;
}
