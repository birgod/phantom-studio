// One step of putting a picture out of focus (PhPictureMix::blur): along one
// axis, or only smaller or larger with no radius at all. Beyond its edges the
// picture goes on as it is there.
Texture2D source : register(t0, space2);
SamplerState sourceSampler : register(s0, space2);

cbuffer BlurBlock : register(b0, space3)
{
    float4 along; // xy: a texel of the source on the way, z: sigma in them,
                  // w: how many each way
};

struct Input
{
    float2 uv : TEXCOORD0;
    float4 position : SV_Position;
};

float4 main(Input input) : SV_Target
{
    float4 sum = source.SampleLevel(sourceSampler, input.uv, 0.0);
    float weights = 1.0;
    int most = (int)along.w;
    for (int i = 1; i <= most; ++i)
    {
        float weight = exp(-0.5 * i * i / (along.z * along.z));
        sum += weight * (source.SampleLevel(sourceSampler, input.uv + along.xy * i, 0.0) +
                         source.SampleLevel(sourceSampler, input.uv - along.xy * i, 0.0));
        weights += 2.0 * weight;
    }
    return sum / weights;
}
