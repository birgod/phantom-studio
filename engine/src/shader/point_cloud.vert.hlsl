cbuffer PointCloudBlock : register(b0, space1)
{
    float4x4 mvp;
    float4 constantColor;
    float4 heightRange;
    float pointSize;
    int colorMode;
    float minIntensity;
    float maxIntensity;
};

struct Input
{
    float3 position : TEXCOORD0;
    float4 color : TEXCOORD1;
    float intensity : TEXCOORD2;
};

struct Output
{
    float4 color : TEXCOORD0;
    float4 position : SV_Position;
    float pointSize : PSIZE;
};

float4 heightColor(float y)
{
    float t = saturate((y - heightRange.x) / max(heightRange.y - heightRange.x, 0.0001));
    return lerp(float4(0.1, 0.35, 1.0, 1.0), float4(1.0, 0.85, 0.1, 1.0), t);
}

Output main(Input input)
{
    Output output;
    output.position = mul(mvp, float4(input.position, 1.0));
    output.pointSize = pointSize;

    if (colorMode == 1) {
        output.color = constantColor;
    } else if (colorMode == 2) {
        float t = saturate((input.intensity - minIntensity) / max(maxIntensity - minIntensity, 0.0001));
        output.color = float4(t, t, t, 1.0);
    } else if (colorMode == 3) {
        output.color = heightColor(input.position.y);
    } else {
        output.color = input.color;
    }

    return output;
}
