// Capsule SDF: distance to the segment, feathered 1px for antialiasing.
struct Input
{
    float4 color : TEXCOORD0;
    float2 pixelPos : TEXCOORD1;
    float4 segment : TEXCOORD2; // xy = p0, zw = p1 (pixels)
    float halfWidth : TEXCOORD3;
};

float4 main(Input input) : SV_Target
{
    float2 a = input.segment.xy;
    float2 ab = input.segment.zw - a;
    float t = saturate(dot(input.pixelPos - a, ab) / max(dot(ab, ab), 1e-6));
    float d = length(input.pixelPos - (a + ab * t));
    float alpha =
        1.0 - smoothstep(input.halfWidth - 0.5, input.halfWidth + 0.5, d);
    return float4(input.color.rgb, input.color.a * alpha);
}
