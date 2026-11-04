// A hole in the picture: where the stand-in for something real is, there is no
// CG, and what is behind it in the composite -- the camera's own frame -- shows.
// Transparent black, drawn opaque, so it writes depth and hides what is behind.

struct Input
{
    float3 worldPos : TEXCOORD0;
    float3 worldNormal : TEXCOORD1;
    float2 texCoord : TEXCOORD2;
    float4 vertexColor : TEXCOORD3;
};

float4 main(Input input) : SV_Target
{
    return (float4)0.0;
}
