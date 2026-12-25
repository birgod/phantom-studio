// The steps of PhAreaPicture, one shader each (see the variants in
// CMakeLists.txt):
//   PH_AREA_PICTURE_TAKE    a picture as the linear light it sends
//   PH_AREA_PICTURE_SMOOTH  one of its sizes, a pixel's neighbours in it

Texture2D sourceMap : register(t0, space2);
SamplerState sourceSmp : register(s0, space2);

cbuffer AreaPictureBlock : register(b0, space3)
{
    float4 params; // xy: one source texel in uv, z: its mip level, w: 1 = signal in
                   // To take a picture z: 1 = only the disk in it
};

struct Input
{
    float2 uv : TEXCOORD0;
};

float4 main(Input input) : SV_Target
{
#ifdef PH_AREA_PICTURE_TAKE
    const float4 color = sourceMap.SampleLevel(sourceSmp, input.uv, 0.0);
    // One infinite or undefined pixel would spread over the whole picture.
    float3 light = min(max(color.rgb, 0.0), 60000.0);
    if (params.w > 0.5)
        light = pow(light, 2.2);
    // What is not part of the surface does not count (alpha).
    const float2 out_ = input.uv * 2.0 - 1.0;
    const float part = params.z > 0.5 && dot(out_, out_) > 1.0 ? 0.0 : 1.0;
    return float4(light * saturate(color.a), 1.0) * part;
#else
    float4 sum = (float4)0.0;
    [unroll]
    for (int i = 0; i < 4; ++i)
        sum += sourceMap.SampleLevel(sourceSmp,
                                     input.uv + (float2(i & 1, i >> 1) - 0.5) * params.xy,
                                     params.z);
    return sum * 0.25;
#endif
}
