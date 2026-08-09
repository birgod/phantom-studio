#include "cubeface.hlsli"
#include "environment.hlsli"

// Composites the six views a panoramic camera rendered into the layout it was
// asked for. Every output pixel is a direction; the direction picks a face and
// a place on it.
//
// The six live in tiles of one texture, so this is one sampler and one draw
// however the layout is shaped.

Texture2D faceAtlas : register(t0, space2);
SamplerState faceSampler : register(s0, space2);

cbuffer PanoramaBlock : register(b0, space3)
{
    // x = layout, y = tiles along one edge of the atlas, z = one atlas texel
    float4 panoramaParams;
    float4 clearColor;
};

struct Input
{
    float2 texCoord : TEXCOORD0;
};

float4 main(Input input) : SV_Target
{
    bool covered;
    float3 dir = phEnvUvToDirection(input.texCoord, (int)panoramaParams.x,
                                    covered);
    // Outside what the layout covers -- a domemaster's corners, the blank cells
    // of a cross. Those are not "nothing was rendered there", they are "there
    // is no direction there", so they take the camera's own background.
    if (!covered)
        return clearColor;

    PhCubeFaceHit hit = phCubeFaceOf(normalize(dir));

    float side = max(panoramaParams.y, 1.0);
    float extent = 1.0 / side;
    // Kept a texel inside the tile: the neighbour is a different direction
    // entirely, and a bilinear tap that reaches it shows as a seam.
    float inset = panoramaParams.z;
    float2 local = clamp(hit.local, inset, 1.0 - inset);
    float2 uv = phCubeFaceTileOrigin(hit.face, side) + local * extent;

    return float4(faceAtlas.SampleLevel(faceSampler, uv, 0).rgb, 1.0);
}
