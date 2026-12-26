// Which thing is seen at each point of a view (PhViewPasses::mark): the bytes of
// its number, or none where something that is no thing is before it.
Texture2D lowMap : register(t0, space2);
SamplerState lowSmp : register(s0, space2);
Texture2D highMap : register(t1, space2);
SamplerState highSmp : register(s1, space2);
Texture2D metresMap : register(t2, space2); // of the things
SamplerState metresSmp : register(s2, space2);
Texture2D seenMap : register(t3, space2); // of everything
SamplerState seenSmp : register(s3, space2);

cbuffer Block : register(b0, space3)
{
    int4 bytes; // x: how many there are
};

struct Input
{
    float2 uv : TEXCOORD0;
    float4 position : SV_Position;
};

float4 main(Input input) : SV_Target
{
    const int3 at = int3(input.position.xy, 0);
    const float metres = metresMap.Load(at).r;
    const float seen = seenMap.Load(at).r;
    // The two are drawn by other shaders, which differ in the last digits.
    if (metres <= 0.0 || (seen > 0.0 && seen < metres * 0.995))
        return (float4)0.0;
    return float4(lowMap.Load(at).r, bytes.x > 1 ? highMap.Load(at).r : 0.0, 0.0, 1.0);
}
