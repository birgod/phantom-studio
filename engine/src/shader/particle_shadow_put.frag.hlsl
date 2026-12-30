// What particles are in the way of a light, for each way it shines, as
// phThroughParticles in lighting.hlsli reads it, from what particle.frag.hlsl
// leaves: how much hides up to four places on the way, or with PH_ENDS where the
// first of those begins and the last one ends.

Texture2D gathered : register(t0, space2);
SamplerState gatheredSmp : register(s0, space2);

struct Input
{
    float2 uv : TEXCOORD0;
    float4 position : SV_Position;
};

float4 main(Input input) : SV_Target
{
    const float4 there = gathered.SampleLevel(gatheredSmp, input.uv, 0);
#ifdef PH_ENDS
    // The first is kept turned round, the larger being the nearer; none is so
    // small that both are less than anything.
    return there.y < -1e20 ? (float4)0.0 : float4(-there.x, there.y, 0.0, 0.0);
#else
    // Black long before.
    return min(there, 30.0);
#endif
}
