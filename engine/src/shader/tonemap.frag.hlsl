// Exposure, tone mapping and display encoding, applied once to the whole HDR
// scene colour. Every lit material used to do its own Reinhard + gamma, which
// meant two surfaces could not agree on what "bright" was and no highlight
// could ever exceed one.

Texture2D sourceMap : register(t0, space2);
SamplerState sourceSmp : register(s0, space2);

// Alpha: the scene is drawn premultiplied -- cleared to a premultiplied colour,
// blended with a premultiplied over -- and the image leaves the chain straight,
// as every texture a layer shows is. So the colour is un-premultiplied before
// it is tone mapped: the curve is for a surface's colour, not for how much of
// the pixel it covers. Feeding FXAA (z=1), the result is premultiplied again,
// because that is what filtering across an edge needs; FXAA undoes it.
cbuffer ToneMapBlock : register(b0, space3)
{
    // x=exposure, y=mode, z=premultiplied output, w=1 for a float target: it
    // holds linear light (phHoldsLinearLight), so nothing is clipped to the
    // display's range or encoded for it.
    float4 params;
    // Eye-dome lighting (PH_TONEMAP_EDL): x=strength, y=radius in pixels,
    // zw=one pixel in uv.
    float4 eyeDome;
    // Rows 2 and 3 of the projection, z and w: what turns a depth back into a
    // distance along the view, perspective or orthographic alike.
    float4 depthToView; // P22, P23, P32, P33
#ifdef PH_TONEMAP_EFFECTS
    float4 bloom;       // rgb: tint x intensity, 0 without
    float4 gradeR;      // The grade as sprite.frag.hlsl has it: the matrix's
    float4 gradeG;      // rows, xyz coefficients and w offset
    float4 gradeB;
    float4 gradeParams; // x: 1 / gamma, y: how much of the table, z: 1 = grade
    float4 lutGrid;     // x: table size, y: tile columns, z: tile rows
    float4 viewGrid;    // the same of the view transform; x: 0 without
    float4 viewOutput;  // what its entries are: x PH_TRANSFER_*, y PH_PRIMARIES_*
#endif
};

#include "tonemap_curves.hlsli"

#ifdef PH_TONEMAP_EFFECTS
#include "coloradjust.hlsli"
#include "dither.hlsli"
#include "glow.hlsli"

Texture2D bloomMap : register(t2, space2);
SamplerState bloomSmp : register(s2, space2);
Texture2D lutMap : register(t3, space2);
SamplerState lutSmp : register(s3, space2);
Texture2D viewMap : register(t4, space2);
SamplerState viewSmp : register(s4, space2);
#endif

#ifdef PH_TONEMAP_EDL
Texture2D depthMap : register(t1, space2);
SamplerState depthSmp : register(s1, space2);

// Distance along the view of a depth, from d * (P32 z + P33) = P22 z + P23.
// The view looks down -z here, so z itself is negative. The cleared depth
// (nothing drawn) is taken as far away.
float viewLog2(float d)
{
    if (d >= 1.0)
        return 16.0;
    float z = (depthToView.y - d * depthToView.w) / (d * depthToView.z - depthToView.x);
    return log2(max(abs(z), 1e-4));
}

// Boucheny's eye-dome lighting: a pixel darkens by how much nearer than it its
// neighbours are, in log distance. Points have no normals to light, and this is
// what shows their shape: edges and folds read as shading, at any scale.
float eyeDomeShade(float2 uv)
{
    float centre = viewLog2(depthMap.SampleLevel(depthSmp, uv, 0).r);
    float response = 0.0;
    [unroll]
    for (int i = 0; i < 8; ++i) {
        float angle = i * 0.785398;
        float2 offset = float2(cos(angle), sin(angle)) * eyeDome.y * eyeDome.zw;
        float neighbour = viewLog2(depthMap.SampleLevel(depthSmp, uv + offset, 0).r);
        response += max(0.0, centre - neighbour);
    }
    return exp(-eyeDome.x * response);
}
#endif

#define PH_TONEMAP_NONE 0
#define PH_TONEMAP_REINHARD 1
#define PH_TONEMAP_ACES 2
#define PH_TONEMAP_NEUTRAL 3
#define PH_TONEMAP_AGX 4 // and its two looks after it
#define PH_TONEMAP_AGX_PUNCHY 6
#define PH_TONEMAP_GT7 7

struct Input
{
    float2 uv : TEXCOORD0;
#ifdef PH_TONEMAP_EFFECTS
    float4 position : SV_Position;
#endif
};

// Narkowicz's fit to the ACES filmic curve. Cheap, and it rolls highlights off
// towards white instead of desaturating them the way Reinhard does.
float3 toneMapACES(float3 x)
{
    const float a = 2.51;
    const float b = 0.03;
    const float c = 2.43;
    const float d = 0.59;
    const float e = 0.14;
    return saturate((x * (a * x + b)) / (x * (c * x + d) + e));
}

#ifdef PH_TONEMAP_EFFECTS
// Exposed light through the view transform's table, as the target shows it.
// The table is looked up by PQ code, as PhColorLut::sample does it.
float3 viewed(float3 color)
{
    const bool linearOut = params.w > 0.5;
    const int transfer = (int)viewOutput.x;
    PhColorLutTaps taps = phColorLutTaps(nitsToPq(color * kReferenceWhiteNits),
                                         viewGrid.xyz);
    float3 signal = lerp(viewMap.SampleLevel(viewSmp, taps.uvLow, 0.0).rgb,
                         viewMap.SampleLevel(viewSmp, taps.uvHigh, 0.0).rgb,
                         taps.blend);
    if (!linearOut && transfer == PH_TRANSFER_SDR)
        return saturate(signal);
    // Out of BT.709 a channel is negative here, and stays so: it is how a
    // float target holds the wider colours an HDR display shows.
    float3 light = signalToLinear(signal, transfer, (int)viewOutput.y);
    return linearOut ? light : pow(toneMapToSdr(light), 1.0 / 2.2);
}
#endif

// Exposed light, as the target shows it.
float3 display(float3 color)
{
    int mode = (int)params.y;
    const bool linearOut = params.w > 0.5;
#ifdef PH_TONEMAP_EFFECTS
    if (viewGrid.x > 0.5)
        return viewed(color);
#endif
    if (mode == PH_TONEMAP_REINHARD)
        color = color / (color + (float3)1.0);
    else if (mode == PH_TONEMAP_ACES)
        color = toneMapACES(color);
    else if (mode == PH_TONEMAP_NEUTRAL)
        color = toneMapNeutral(color);
    else if (mode >= PH_TONEMAP_AGX && mode <= PH_TONEMAP_AGX_PUNCHY)
        color = toneMapAgx(color, mode - PH_TONEMAP_AGX);
    else if (mode == PH_TONEMAP_GT7)
        color = toneMapGt7(color);
    else
        color = linearOut ? max(color, 0.0) : saturate(color);

    // Display encoding. Matches the 2.2 the material shaders use to decode
    // base colour textures, so an unlit surface round-trips exactly when tone
    // mapping is off. A float target keeps the light as it is.
    if (!linearOut)
        color = pow(color, (float3)(1.0 / 2.2));
    return color;
}

#ifdef PH_TONEMAP_EFFECTS
// Corrected as a signal, whatever the target holds, as a layer's grade is.
float3 graded(float3 color)
{
    const bool linearOut = params.w > 0.5;
    if (linearOut)
        color = pow(max(color, 0.0), 1.0 / 2.2);
    color = phColorAdjust(color, gradeR, gradeG, gradeB, gradeParams.x);
    if (gradeParams.y > 0.0) {
        PhColorLutTaps taps = phColorLutTaps(color, lutGrid.xyz);
        float3 looked = lerp(lutMap.SampleLevel(lutSmp, taps.uvLow, 0.0).rgb,
                             lutMap.SampleLevel(lutSmp, taps.uvHigh, 0.0).rgb,
                             taps.blend);
        color = lerp(color, looked, gradeParams.y);
    }
    return linearOut ? pow(color, 2.2) : color;
}
#endif

float4 main(Input input) : SV_Target
{
    float4 source = sourceMap.Sample(sourceSmp, input.uv);
    // Only partial coverage is divided out. Nothing covers a pixel with no
    // alpha, and whatever light is in it -- something additive over nothing --
    // has no straight colour to be; alpha past one is additive blending piling
    // up, and the pixel is simply covered.
    float3 color = source.a > 0.0 && source.a < 1.0 ? source.rgb / source.a : source.rgb;
    float alpha = saturate(source.a);
#ifdef PH_TONEMAP_EFFECTS
    if (max(bloom.r, max(bloom.g, bloom.b)) > 0.0) {
        float3 light = bloomMap.SampleLevel(bloomSmp, input.uv, 0.0).rgb * bloom.rgb;
        float4 over = phLightOver(display((color + light) * params.x),
                                  display(light * params.x), alpha);
        color = over.rgb;
        alpha = over.a;
    } else {
        color = display(color * params.x);
    }
#else
    color = display(color * params.x);
#endif
#ifdef PH_TONEMAP_EFFECTS
    if (eyeDome.x > 0.0)
        color *= eyeDomeShade(input.uv);
    // The colour without its coverage: a grade that lifts black must not make
    // something out of a hole.
    if (gradeParams.z > 0.5)
        color = graded(color);
    if (params.w < 0.5)
        color = saturate(color + phDither8(input.position.xy));
#elif defined(PH_TONEMAP_EDL)
    color *= eyeDomeShade(input.uv);
#endif
    return params.z > 0.5 ? float4(color * alpha, alpha) : float4(color, alpha);
}
