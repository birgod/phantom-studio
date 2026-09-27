// Mix two pictures of the same place: the one going out and the one coming in.
//
// Both were drawn alpha-over onto transparent black, so they are premultiplied
// -- and a premultiplied mix is exact for content with holes in it, where
// fading two layers' opacities against each other lets what is behind show
// through halfway. The pipeline composites the result premultiplied.

Texture2D fromMap : register(t0, space2);
SamplerState fromSmp : register(s0, space2);
Texture2D toMap : register(t1, space2);
SamplerState toSmp : register(s1, space2);

cbuffer TransitionBlock : register(b0, space3)
{
    float4 params; // x: progress 0..1, y: opacity
};

struct Input
{
    float2 texCoord : TEXCOORD0;
};

float4 main(Input input) : SV_Target
{
    float4 from = fromMap.Sample(fromSmp, input.texCoord);
    float4 to = toMap.Sample(toSmp, input.texCoord);
    return lerp(from, to, params.x) * params.y;
}
