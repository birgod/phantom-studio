// What was drawn at its texture coordinates, made a texture of (PhUvPicture):
// the pixels round it that nothing covers take the colour nearest to them.
Texture2D pictureMap : register(t0, space2);
SamplerState pictureSmp : register(s0, space2);
Texture2D wayMap : register(t1, space2); // to it, in pixels, w: 1 where there is one
SamplerState waySmp : register(s1, space2);

cbuffer Block : register(b0, space3)
{
    int4 sizes;        // xy: of the picture, z: how wide the border is
    int4 params;       // x: left to right, y: upside down
    float4 background; // premultiplied, as the picture is
};

struct Input
{
    float2 uv : TEXCOORD0;
    float4 position : SV_Position;
};

float4 main(Input input) : SV_Target
{
    const int2 here = int2(input.position.xy);
    const int2 at = int2(params.x != 0 ? sizes.x - 1 - here.x : here.x,
                         params.y != 0 ? sizes.y - 1 - here.y : here.y);
    float4 colour = pictureMap.Load(int3(at, 0));
    if (colour.a <= 0.0 && sizes.z > 0)
    {
        const float4 way = wayMap.Load(int3(at, 0));
        if (way.w > 0.5 && dot(way.xy, way.xy) <= float(sizes.z) * float(sizes.z))
            colour = pictureMap.Load(int3(at + int2(way.xy), 0));
    }
    return colour + background * (1.0 - colour.a);
}
