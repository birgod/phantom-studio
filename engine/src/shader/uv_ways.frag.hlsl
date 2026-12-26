// The way from each pixel to the nearest one that is covered (PhUvPicture).
Texture2D pictureMap : register(t0, space2);
SamplerState pictureSmp : register(s0, space2);
Texture2D wayMap : register(t1, space2); // to it, in pixels, w: 1 where there is one
SamplerState waySmp : register(s1, space2);

cbuffer Block : register(b0, space3)
{
    int4 sizes; // xy: of the picture, w: how far this step looks, 0 the first
    int4 params;
    float4 background;
};

struct Input
{
    float2 uv : TEXCOORD0;
    float4 position : SV_Position;
};

float4 main(Input input) : SV_Target
{
    const int2 here = int2(input.position.xy);
    // The nearest of what those so many pixels away know (jump flooding).
    if (sizes.w == 0)
        return float4(0.0, 0.0, 0.0, pictureMap.Load(int3(here, 0)).a > 0.0 ? 1.0 : 0.0);
    float4 best = (float4)0.0;
    float nearest = 0.0;
    for (int y = -1; y <= 1; ++y)
        for (int x = -1; x <= 1; ++x)
        {
            const int2 by = int2(x, y) * sizes.w;
            const int2 at = here + by;
            if (any(at < 0) || any(at >= sizes.xy))
                continue;
            const float4 there = wayMap.Load(int3(at, 0));
            if (there.w < 0.5)
                continue;
            const float2 way = there.xy + float2(by);
            const float far = dot(way, way);
            if (best.w < 0.5 || far < nearest)
            {
                best = float4(way, 0.0, 1.0);
                nearest = far;
            }
        }
    return best;
}
