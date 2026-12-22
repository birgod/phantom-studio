// FXAA: fast approximate anti-aliasing over the finished image.
//
// Runs after tone mapping, on display-encoded colour, because its luma
// heuristics are calibrated for perceptual brightness -- given linear HDR it
// would find edges in the wrong places and leave the dark ones aliased.
//
// This is the quality form of NVIDIA's FXAA 3.11 (Timothy Lottes), the one
// Unity, Unreal and Godot ship, after Simon Rodriguez's compact rewrite of it.
// Each edge pixel is classified as lying on a horizontal or a vertical edge,
// the edge is walked both ways to find where it ends, and the pixel is moved
// across the edge by how far along that run it sits -- a single bilinear tap at
// most half a pixel away. The compact console form this replaced blurred along
// an estimated direction for up to eight pixels, which smeared text and thin
// lines painted in textures far more than the stair steps it was smoothing.
//
// ⚠️ The image may have holes: a camera drawing into a texture over nothing
// leaves it transparent where it sees nothing. So the source is premultiplied
// (tone mapping writes it so for this pass), every tap is filtered as a whole
// RGBA, and the result goes out straight. Blurring only the colour against the
// transparent black beside an edge, and keeping the centre's alpha, left the
// edge opaque and darkened -- a black rim on everything shown over something.
// The edge is also found by its alpha: a dark surface against nothing has no
// luma step to find.

Texture2D sourceMap : register(t0, space2);
SamplerState sourceSmp : register(s0, space2);

cbuffer FxaaBlock : register(b0, space3)
{
    float4 params; // xy=1/resolution, z=edge threshold, w=minimum threshold
    float4 output; // x=1 leaves the result premultiplied, for another pass
};

// How far each step of the edge search goes, in pixels: FXAA 3.11's quality
// preset 39 -- single pixels near the start, where most edges end, then
// longer strides so a long, shallow edge still finds its ends in twelve steps.
static const int FXAA_SEARCH_STEPS = 12;
static const float FXAA_SEARCH_STRIDE[FXAA_SEARCH_STEPS] = {
    1.0, 1.0, 1.0, 1.0, 1.0, 1.5, 2.0, 2.0, 2.0, 2.0, 4.0, 8.0
};

// How much a pixel brighter or darker than everything around it -- a feature
// thinner than a pixel -- is blended into its surroundings. NVIDIA's default
// is 0.75 and Unity's 0.65; lower keeps more of what is painted in a texture.
static const float FXAA_SUBPIXEL = 0.5;

struct Input
{
    float2 uv : TEXCOORD0;
};

float fxaaLuma(float3 rgb)
{
    return dot(rgb, float3(0.299, 0.587, 0.114));
}

// What the edge search compares. Alpha is a constant on an opaque image, so it
// cancels from every difference taken of it and the filter is FXAA as is.
float fxaaKey(float4 rgba)
{
    return fxaaLuma(rgba.rgb) + rgba.a;
}

float4 straight(float4 premultiplied)
{
    return premultiplied.a > 0.0 && output.x < 0.5
               ? float4(premultiplied.rgb / premultiplied.a, premultiplied.a)
               : premultiplied;
}

// Explicit level: these taps sit in loops and branches, where the derivatives
// an implicit level needs are undefined. The source has one level anyway.
float4 tap(float2 uv)
{
    return sourceMap.SampleLevel(sourceSmp, uv, 0.0);
}

float keyAt(float2 uv)
{
    return fxaaKey(tap(uv));
}

float4 main(Input input) : SV_Target
{
    const float2 texel = params.xy;
    const float2 uv = input.uv;

    // "Down" and "left" are the negative directions in texture space, whatever
    // way up the picture is: the filter only needs them to be opposite.
    float4 center = tap(uv);
    float4 down = tap(uv + float2(0.0, -texel.y));
    float4 up = tap(uv + float2(0.0, texel.y));
    float4 left = tap(uv + float2(-texel.x, 0.0));
    float4 right = tap(uv + float2(texel.x, 0.0));

    float lumaMin = min(fxaaLuma(center.rgb),
                        min(min(fxaaLuma(down.rgb), fxaaLuma(up.rgb)),
                            min(fxaaLuma(left.rgb), fxaaLuma(right.rgb))));
    float lumaMax = max(fxaaLuma(center.rgb),
                        max(max(fxaaLuma(down.rgb), fxaaLuma(up.rgb)),
                            max(fxaaLuma(left.rgb), fxaaLuma(right.rgb))));
    float alphaMin = min(center.a, min(min(down.a, up.a), min(left.a, right.a)));
    float alphaMax = max(center.a, max(max(down.a, up.a), max(left.a, right.a)));

    // Flat enough to leave alone. Most of the frame takes this path, which is
    // what makes the filter cheap.
    if (lumaMax - lumaMin < max(params.w, lumaMax * params.z) &&
        alphaMax - alphaMin < max(params.w, alphaMax * params.z))
        return straight(center);

    float keyC = fxaaKey(center);
    float keyD = fxaaKey(down);
    float keyU = fxaaKey(up);
    float keyL = fxaaKey(left);
    float keyR = fxaaKey(right);
    float keyMin = min(keyC, min(min(keyD, keyU), min(keyL, keyR)));
    float keyMax = max(keyC, max(max(keyD, keyU), max(keyL, keyR)));
    float keyRange = keyMax - keyMin;

    float keyDL = keyAt(uv + float2(-texel.x, -texel.y));
    float keyUR = keyAt(uv + float2(texel.x, texel.y));
    float keyUL = keyAt(uv + float2(-texel.x, texel.y));
    float keyDR = keyAt(uv + float2(texel.x, -texel.y));

    // Which way the edge runs: the second derivative across rows against the
    // one across columns, the centre's weighted double.
    float keyDownUp = keyD + keyU;
    float keyLeftRight = keyL + keyR;
    float keyLeftCorners = keyDL + keyUL;
    float keyDownCorners = keyDL + keyDR;
    float keyRightCorners = keyDR + keyUR;
    float keyUpCorners = keyUR + keyUL;
    float edgeHorizontal = abs(-2.0 * keyL + keyLeftCorners) +
                           abs(-2.0 * keyC + keyDownUp) * 2.0 +
                           abs(-2.0 * keyR + keyRightCorners);
    float edgeVertical = abs(-2.0 * keyU + keyUpCorners) +
                         abs(-2.0 * keyC + keyLeftRight) * 2.0 +
                         abs(-2.0 * keyD + keyDownCorners);
    bool horizontal = edgeHorizontal >= edgeVertical;

    // Which side of the pixel the edge lies on: the steeper of the two steps
    // across it.
    float stepLength = horizontal ? texel.y : texel.x;
    float key1 = horizontal ? keyD : keyL;
    float key2 = horizontal ? keyU : keyR;
    float gradient1 = key1 - keyC;
    float gradient2 = key2 - keyC;
    bool steepest1 = abs(gradient1) >= abs(gradient2);
    float gradientScaled = 0.25 * max(abs(gradient1), abs(gradient2));
    float localAverage;
    if (steepest1) {
        stepLength = -stepLength;
        localAverage = 0.5 * (key1 + keyC);
    } else {
        localAverage = 0.5 * (key2 + keyC);
    }

    // Walk along the edge, half a pixel over onto it -- where a bilinear tap
    // reads the average of both sides -- until the average stops matching:
    // that is where the edge ends.
    float2 edgeUv = uv;
    if (horizontal)
        edgeUv.y += stepLength * 0.5;
    else
        edgeUv.x += stepLength * 0.5;
    float2 stride = horizontal ? float2(texel.x, 0.0) : float2(0.0, texel.y);

    float2 uv1 = edgeUv - stride * FXAA_SEARCH_STRIDE[0];
    float2 uv2 = edgeUv + stride * FXAA_SEARCH_STRIDE[0];
    float end1 = keyAt(uv1) - localAverage;
    float end2 = keyAt(uv2) - localAverage;
    bool reached1 = abs(end1) >= gradientScaled;
    bool reached2 = abs(end2) >= gradientScaled;
    if (!reached1)
        uv1 -= stride * FXAA_SEARCH_STRIDE[1];
    if (!reached2)
        uv2 += stride * FXAA_SEARCH_STRIDE[1];

    [loop]
    for (int i = 2; i < FXAA_SEARCH_STEPS && !(reached1 && reached2); ++i) {
        if (!reached1) {
            end1 = keyAt(uv1) - localAverage;
            reached1 = abs(end1) >= gradientScaled;
            if (!reached1)
                uv1 -= stride * FXAA_SEARCH_STRIDE[i];
        }
        if (!reached2) {
            end2 = keyAt(uv2) - localAverage;
            reached2 = abs(end2) >= gradientScaled;
            if (!reached2)
                uv2 += stride * FXAA_SEARCH_STRIDE[i];
        }
    }

    // How far the pixel is from the nearer end, as a share of the edge's run.
    // A pixel at an end of the run is moved half a pixel across the edge, one
    // in the middle not at all: that is what turns a stair step into a ramp.
    float distance1 = horizontal ? uv.x - uv1.x : uv.y - uv1.y;
    float distance2 = horizontal ? uv2.x - uv.x : uv2.y - uv.y;
    bool nearer1 = distance1 < distance2;
    float distanceNearer = min(distance1, distance2);
    float runLength = distance1 + distance2;

    // Only when the edge ends the way the centre leans: otherwise this pixel is
    // on the far side of the step and stays put.
    bool centerBelow = keyC < localAverage;
    bool endsRight = ((nearer1 ? end1 : end2) < 0.0) != centerBelow;
    float offset = endsRight ? 0.5 - distanceNearer / runLength : 0.0;

    // A feature thinner than a pixel has no edge to walk; blend it by how much
    // it stands out from its neighbourhood instead.
    float keyAverage = (2.0 * (keyDownUp + keyLeftRight) + keyLeftCorners +
                        keyRightCorners) / 12.0;
    // The range is never zero here -- the pixel passed the threshold on luma
    // or alpha -- unless the two cancel exactly in the key.
    float subpixel = saturate(abs(keyAverage - keyC) / max(keyRange, 1e-5));
    subpixel = (-2.0 * subpixel + 3.0) * subpixel * subpixel;
    offset = max(offset, subpixel * subpixel * FXAA_SUBPIXEL);

    float2 finalUv = uv;
    if (horizontal)
        finalUv.y += offset * stepLength;
    else
        finalUv.x += offset * stepLength;
    return straight(tap(finalUv));
}
