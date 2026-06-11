// Line SDF, feathered 1px for antialiasing. Round caps use the capsule
// distance; butt caps cut the line off exactly at the endpoints.
struct Input
{
    float4 color : TEXCOORD0;
    float2 pixelPos : TEXCOORD1;
    float4 segment : TEXCOORD2; // xy = p0, zw = p1 (pixels)
    float2 params : TEXCOORD3;  // x = half width, y = cap (0 round, 1 butt)
};

float4 main(Input input) : SV_Target
{
    float2 a = input.segment.xy;
    float2 ab = input.segment.zw - a;
    float len2 = max(dot(ab, ab), 1e-6);
    float t = dot(input.pixelPos - a, ab) / len2;
    float halfWidth = input.params.x;

    float alpha;
    if (input.params.y > 0.5)
    {
        float dLine = length(input.pixelPos - (a + ab * t));
        float len = sqrt(len2);
        float along = t * len;
        alpha = (1.0 - smoothstep(halfWidth - 0.5, halfWidth + 0.5, dLine)) *
                smoothstep(-0.5, 0.5, along) *
                (1.0 - smoothstep(len - 0.5, len + 0.5, along));
    }
    else
    {
        float d = length(input.pixelPos - (a + ab * saturate(t)));
        alpha = 1.0 - smoothstep(halfWidth - 0.5, halfWidth + 0.5, d);
    }
    return float4(input.color.rgb, input.color.a * alpha);
}
