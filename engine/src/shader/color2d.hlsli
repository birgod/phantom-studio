// What a 2D draw's colours are and what it draws into, for every 2D material
// shader. PhShapeRenderer2d fills it for each draw (PhColorBlock2d), at the
// slot after the material's own block.
//
// The engine's rule (phHoldsLinearLight): a float texture holds linear light,
// any other one an SDR picture's signal, 2.2-encoded. An HDR scene draws its
// canvases in linear light; an SDR one in signal, as it always has. So a draw
// takes its texel from what the texture holds to what the target takes, and
// its authored colours -- a tint, a fill, chosen on screen -- from signal to
// that too. 2.2 both ways, the same the 3D materials decode with: a power law
// carries a multiplication through unchanged, so an SDR picture times its tint
// is the same picture in either target.

#ifndef PH_COLOR2D_HLSLI
#define PH_COLOR2D_HLSLI

#include "colorspace.hlsli"
#include "dither.hlsli"

// Where a shader has no block of its own before it, it says so.
#ifndef PH_COLOR2D_SLOT
#define PH_COLOR2D_SLOT b1
#endif

cbuffer ColorBlock2d : register(PH_COLOR2D_SLOT, space3)
{
    // x: 1 when the texture holds linear light, y: 1 when the target takes it,
    // z: 1 when the draw multiplies what is under it,
    // w: 1 when the texture's colour is premultiplied (a canvas's).
    int4 colorSpaces;
    // The least (xy) and the most (zw) of the texture's coordinates that are
    // of the part being drawn. All 0: all of it is.
    float4 texturePart;
};

// Where to take the texel from, so that a filter does not mix in what is next
// to the part: the picture before on a sheet of them, what is cropped away.
float2 phInPart(float2 uv)
{
    return texturePart.z > 0.0 ? clamp(uv, texturePart.xy, texturePart.zw) : uv;
}

bool phSourceLinear() { return colorSpaces.x != 0; }
bool phTargetLinear() { return colorSpaces.y != 0; }

float3 phDecode22(float3 signal) { return pow(max(signal, 0.0), 2.2); }
float3 phEncode22(float3 light) { return pow(max(light, 0.0), 1.0 / 2.2); }

// A texel as sampled, with its colour straight: what every material goes on
// from.
float4 phStraight(float4 texel)
{
    if (colorSpaces.w != 0 && texel.a > 0.0)
        texel.rgb /= saturate(texel.a);
    return texel;
}

// A texel, as the target takes it. Linear light into an SDR target is toned
// down to fit first (toneMapToSdr), as an HDR picture is anywhere SDR shows it.
float3 phTexelToTarget(float3 texel)
{
    if (phSourceLinear() == phTargetLinear())
        return texel;
    if (phTargetLinear())
        return phDecode22(texel);
    return phEncode22(toneMapToSdr(texel));
}

float4 phTexelToTarget(float4 texel)
{
    return float4(phTexelToTarget(texel.rgb), texel.a);
}

// A texel as a signal, for what is defined on one (a grade: its contrast pivot
// and gamma are about what the eye sees). Linear light is encoded unclipped.
float3 phTexelToSignal(float3 texel)
{
    return phSourceLinear() ? phEncode22(texel) : texel;
}

// What phTexelToSignal gave, worked on, as the target takes it.
float3 phSignalToTarget(float3 signal)
{
    if (phTargetLinear())
        return phDecode22(signal);
    return phSourceLinear() ? phEncode22(toneMapToSdr(phDecode22(signal)))
                            : signal;
}

// An authored colour (a signal, as picked on screen), as the target takes it.
float3 phColorToTarget(float3 color)
{
    return phTargetLinear() ? phDecode22(color) : color;
}

float4 phColorToTarget(float4 color)
{
    return float4(phColorToTarget(color.rgb), color.a);
}

// What a 2D material returns: its colour, straight, in the target's terms. The
// alpha fades a multiply towards 1, which is "no change"; every other blend
// takes the alpha itself.
float4 phBlendOutput(float4 color)
{
    if (colorSpaces.z != 0)
        color.rgb = lerp((float3)1.0, color.rgb, saturate(color.a));
    return color;
}

// What phBlendOutput gave of a picture of light, for the 8 bits of an SDR canvas:
// dithered, as light is wherever it gets there.
float4 phLightOutput(float4 color, float2 pixel)
{
    if (phTargetLinear())
        return color;
    const float cover = colorSpaces.z != 0 ? 1.0 : saturate(color.a);
    if (cover >= 1.0)
        color.rgb = phLightTo8(float4(color.rgb, 1.0), pixel).rgb;
    else
    {
        // Before the blend, which leaves as much of it as of the colour.
        const float3 rgb = saturate(color.rgb);
        color.rgb = rgb + phDither8(pixel) * (1.0 - 0.25 * rgb) /
                              max(cover, 1.0 / 255.0);
    }
    return color;
}

// The same of a draw that may show a picture of either kind.
float4 phBlendOutput(float4 color, float2 pixel)
{
    color = phBlendOutput(color);
    return phSourceLinear() ? phLightOutput(color, pixel) : color;
}

#endif
