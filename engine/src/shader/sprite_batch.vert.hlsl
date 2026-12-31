// Pictures on quads, one instance each (PhSpriteBatch2d): PhShape2d::rect() as
// sprite.vert.hlsl has it, corner for corner.
struct Input
{
    float4 xAxis : TEXCOORD0; // where the unit square goes in clip space
    float4 yAxis : TEXCOORD1;
    float4 origin : TEXCOORD2;
    float4 corners : TEXCOORD3; // uv at (0, 0), and at (1, 1)
    float4 part : TEXCOORD4;
    float4 tint : TEXCOORD5;
    uint vertex : SV_VertexID;
};

struct Output
{
    float2 texCoord : TEXCOORD0;
    nointerpolation float4 part : TEXCOORD1;
    nointerpolation float4 tint : TEXCOORD2;
    float4 position : SV_Position;
};

static const float2 kCorners[6] = {{0, 0}, {1, 0}, {1, 1}, {0, 0}, {1, 1}, {0, 1}};

Output main(Input input)
{
    const float2 at = kCorners[input.vertex];
    Output output;
    output.texCoord = float2(at.x > 0.5 ? input.corners.z : input.corners.x,
                             at.y > 0.5 ? input.corners.w : input.corners.y);
    output.part = input.part;
    output.tint = input.tint;
    // As sprite.vert.hlsl multiplies, not a sum of its own: rounded otherwise,
    // an edge is a hair off what the sprite drawn by itself has.
    const float4x4 mvp = transpose(
        float4x4(input.xAxis, input.yAxis, (float4)0.0, input.origin));
    output.position = mul(mvp, float4(at, 0.0, 1.0));
    return output;
}
