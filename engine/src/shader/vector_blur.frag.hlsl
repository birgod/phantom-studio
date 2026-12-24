// One step of putting a layer out of focus: along one axis, or half as large
// with no radius at all.
#include "vector.hlsli"

Texture2D source : register(t0, space2);
SamplerState sourceSampler : register(s0, space2);

cbuffer BlurBlock : register(b0, space3)
{
    float4 place;    // the target's origin in the picture, and its pixels' size
    float4 sourceAt; // phVectorTexel
    float4 along;    // xy: a pixel of the source on the way, z: sigma in them,
                     // w: how many each way
};

float4 main(float4 position : SV_Position) : SV_Target
{
    float2 at = place.xy + position.xy * place.zw;
    float4 sum = phVectorTexel(source, sourceSampler, sourceAt, at);
    float weights = 1.0;
    int most = (int)along.w;
    for (int i = 1; i <= most; ++i)
    {
        float weight = exp(-0.5 * i * i / (along.z * along.z));
        sum += weight * (phVectorTexel(source, sourceSampler, sourceAt,
                                       at + along.xy * i) +
                         phVectorTexel(source, sourceSampler, sourceAt,
                                       at - along.xy * i));
        weights += 2.0 * weight;
    }
    return sum / weights;
}
