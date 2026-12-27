#ifdef PH_MARK
#include "mark_share.hlsli"
#endif

struct Input
{
    float4 color : TEXCOORD0;
    float2 offset : TEXCOORD1;
#ifdef PH_MARK
    // Which splat it is, and which picture.
    nointerpolation uint2 number : TEXCOORD2;
    float4 position : SV_Position;
#endif
};

// Premultiplied: drawn farthest first with One, OneMinusSrcAlpha.
float4 main(Input input) : SV_Target
{
    const float r2 = dot(input.offset, input.offset);
    if (r2 > 9.0)
        discard;
    const float alpha = min(0.99, input.color.a * exp(-0.5 * r2));
    if (alpha < 1.0 / 255.0)
        discard;
#ifdef PH_MARK
    if (!phIsMarked(alpha, input.position.xy, input.number.x, input.number.y))
        discard;
    return (float4)1.0;
#else
    return float4(input.color.rgb * alpha, alpha);
#endif
}
