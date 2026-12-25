// A picture drawn out along the way it moved (PhPictureMix::smear): what was at
// each point of the target at several moments, all of them as much of it.
Texture2D source : register(t0, space2);
SamplerState sourceSampler : register(s0, space2);

#define PH_MOST_MOMENTS 32

cbuffer SmearBlock : register(b0, space3)
{
    // For each moment, from a pixel of the target to the source's uv: two rows.
    float4 places[PH_MOST_MOMENTS * 2];
    // Left, top, right, bottom: 1 where the source goes on past its edge as it
    // is there, and does not end.
    float4 goesOn;
    float4 size; // xy: of the source in texels, z: moments, w: a share of each
};

struct Input
{
    float2 uv : TEXCOORD0;
    float4 position : SV_Position;
};

float4 main(Input input) : SV_Target
{
    const float3 here = float3(input.position.xy, 1.0);
    float4 sum = 0.0;
    const int count = (int)size.z;
    for (int i = 0; i < count; ++i)
    {
        const float2 at = float2(dot(places[i * 2].xyz, here), dot(places[i * 2 + 1].xyz, here));
        const float4 within = saturate(float4(at, 1.0 - at) * size.xyxy + 0.5);
        const float4 left = max(within, goesOn);
        sum += source.SampleLevel(sourceSampler, at, 0.0) * (left.x * left.y * left.z * left.w);
    }
    return sum * size.w;
}