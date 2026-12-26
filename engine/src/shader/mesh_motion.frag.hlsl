struct Input
{
    float3 isAt : TEXCOORD0;
    float3 wasAt : TEXCOORD1;
    float metres : TEXCOORD2;
};

// xy: how far it came, -1 to 1 across the picture, z: how far away it is, w: 1.
float4 main(Input input) : SV_Target
{
    // What the camera has passed was at its edge.
    return float4(input.isAt.xy / input.isAt.z -
                      input.wasAt.xy / max(input.wasAt.z, 1e-3),
                  input.metres, 1.0);
}
