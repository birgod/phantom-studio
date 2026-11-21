struct Input
{
    float4 color : TEXCOORD0;
    float2 offset : TEXCOORD1;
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
    return float4(input.color.rgb * alpha, alpha);
}
