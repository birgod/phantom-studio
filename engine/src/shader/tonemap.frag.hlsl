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
};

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

struct Input
{
    float2 uv : TEXCOORD0;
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

float4 main(Input input) : SV_Target
{
    float4 source = sourceMap.Sample(sourceSmp, input.uv);
    // Only partial coverage is divided out. Nothing covers a pixel with no
    // alpha, and whatever light is in it -- something additive over nothing --
    // has no straight colour to be; alpha past one is additive blending piling
    // up, and the pixel is simply covered.
    float3 color = source.a > 0.0 && source.a < 1.0 ? source.rgb / source.a : source.rgb;
    color *= params.x;

    int mode = (int)params.y;
    const bool linearOut = params.w > 0.5;
    if (mode == PH_TONEMAP_REINHARD)
        color = color / (color + (float3)1.0);
    else if (mode == PH_TONEMAP_ACES)
        color = toneMapACES(color);
    else
        color = linearOut ? max(color, 0.0) : saturate(color);

    // Display encoding. Matches the 2.2 the material shaders use to decode
    // base colour textures, so an unlit surface round-trips exactly when tone
    // mapping is off. A float target keeps the light as it is.
    if (!linearOut)
        color = pow(color, (float3)(1.0 / 2.2));
#ifdef PH_TONEMAP_EDL
    color *= eyeDomeShade(input.uv);
#endif
    float alpha = saturate(source.a);
    return params.z > 0.5 ? float4(color * alpha, alpha) : float4(color, alpha);
}
