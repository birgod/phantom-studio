// Scaled YCoCg (Hap Q) -> RGB.
//
// The source is a BC3 texture whose channels are not colour: alpha carries
// luma, red and green carry the chroma pair, and blue carries a per-block scale
// that was applied to the chroma before compression (chroma uses the endpoint
// interpolation of BC3's colour block, so scaling it first is what buys back
// the precision). Undoing that scale is the whole job here.
//
// Run once at upload into an RGBA8 texture, so nothing downstream has to know
// the frame arrived this way.

Texture2D sourceMap : register(t0, space2);
SamplerState sourceSmp : register(s0, space2);

struct Input
{
    float2 uv : TEXCOORD0;
};

float4 main(Input input) : SV_Target
{
    float4 CoCgSY = sourceMap.Sample(sourceSmp, input.uv);

    // 128/255: the chroma pair is stored unsigned around a midpoint.
    CoCgSY.xy -= 0.50196078431373;

    float scale = (CoCgSY.z * (255.0 / 8.0)) + 1.0;
    float Co = CoCgSY.x / scale;
    float Cg = CoCgSY.y / scale;
    float Y = CoCgSY.w;

    return float4(Y + Co - Cg, Y + Cg, Y - Co - Cg, 1.0);
}
