// The red of each of three textures, in a channel of its own.

Texture2D<float4> first : register(t0, space2);
SamplerState firstSampler : register(s0, space2);
Texture2D<float4> second : register(t1, space2);
SamplerState secondSampler : register(s1, space2);
Texture2D<float4> third : register(t2, space2);
SamplerState thirdSampler : register(s2, space2);

float4 main() : SV_Target0
{
    const float2 middle = float2(0.5, 0.5);
    return float4(first.SampleLevel(firstSampler, middle, 0).r,
                  second.SampleLevel(secondSampler, middle, 0).r,
                  third.SampleLevel(thirdSampler, middle, 0).r, 1.0);
}
