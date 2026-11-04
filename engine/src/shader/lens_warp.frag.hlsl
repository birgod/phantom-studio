// The scene as a lens bends it. The scene was drawn straight, a little wider
// than the picture, and warpMap says where in it each part of the picture looks.
//
// The map is a coarse grid and is read here by hand, four texels at a time: it
// holds positions in 32-bit float, where half a percent of a 16-bit one would be
// most of a pixel, and a device need not filter 32-bit textures.

Texture2D sceneMap : register(t0, space2);
SamplerState sceneSmp : register(s0, space2);
Texture2D warpMap : register(t1, space2);
SamplerState warpSmp : register(s1, space2);

// As PhLensWarp makes it.
#define MAP_COLUMNS 65
#define MAP_ROWS 37

struct Input
{
    float2 uv : TEXCOORD0;
};

float4 main(Input input) : SV_Target
{
    const float2 at = input.uv * float2(MAP_COLUMNS - 1, MAP_ROWS - 1);
    const int2 cell = min(int2(at), int2(MAP_COLUMNS - 2, MAP_ROWS - 2));
    const float2 f = at - float2(cell);
    const float2 top = lerp(warpMap.Load(int3(cell, 0)).xy,
                            warpMap.Load(int3(cell + int2(1, 0), 0)).xy, f.x);
    const float2 bottom = lerp(warpMap.Load(int3(cell + int2(0, 1), 0)).xy,
                               warpMap.Load(int3(cell + int2(1, 1), 0)).xy, f.x);
    const float2 uv = lerp(top, bottom, f.y);
    if (any(uv < 0.0) || any(uv > 1.0))
        return float4(0.0, 0.0, 0.0, 0.0);
    return sceneMap.SampleLevel(sceneSmp, uv, 0.0);
}
