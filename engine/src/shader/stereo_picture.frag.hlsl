// Two eyes' pictures in one (PhStereoPicture).
Texture2D leftMap : register(t0, space2);
SamplerState leftSmp : register(s0, space2);
Texture2D rightMap : register(t1, space2);
SamplerState rightSmp : register(s1, space2);

// As PhStereoLayout counts them.
#define PH_STEREO_SIDE_BY_SIDE 1
#define PH_STEREO_OVER_UNDER 2
#define PH_STEREO_LEFT_EYE 3
#define PH_STEREO_RIGHT_EYE 4
#define PH_STEREO_ANAGLYPH 5
#define PH_STEREO_CHECKERBOARD 6

cbuffer Block : register(b0, space3)
{
    int4 params; // x: the layout, y: 1 when squeezed, zw: where the right one is
    int4 sizes;  // xy: of an eye's picture
};

struct Input
{
    float2 uv : TEXCOORD0;
    float4 position : SV_Position;
};

float4 eyeAt(bool right, int2 at)
{
    at = clamp(at, 0, sizes.xy - 1);
    return right ? rightMap.Load(int3(at, 0)) : leftMap.Load(int3(at, 0));
}

float4 main(Input input) : SV_Target
{
    const int2 at = int2(input.position.xy);
    const int layout = params.x;
    if (layout == PH_STEREO_ANAGLYPH)
    {
        const float4 left = eyeAt(false, at);
        const float4 right = eyeAt(true, at);
        return float4(left.r, right.g, right.b, max(left.a, right.a));
    }
    if (layout == PH_STEREO_CHECKERBOARD)
        return eyeAt(((at.x + at.y) & 1) != 0, at);
    if (layout == PH_STEREO_LEFT_EYE || layout == PH_STEREO_RIGHT_EYE)
        return eyeAt(layout == PH_STEREO_RIGHT_EYE, at);

    const bool across = layout == PH_STEREO_SIDE_BY_SIDE;
    const bool right = across ? at.x >= params.z : at.y >= params.w;
    const int2 own = right ? at - params.zw : at;
    if (params.y == 0)
        return eyeAt(right, own);
    // Two of its pixels to one.
    const int2 step = across ? int2(1, 0) : int2(0, 1);
    const int2 first = own * (1 + step);
    return 0.5 * (eyeAt(right, first) + eyeAt(right, first + step));
}
