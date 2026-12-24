// A picture of paths (PhVectorRenderer2d), in its pixels from the top-left. A
// target may hold only a part of it, and smaller: `at` says which.
#ifndef PH_VECTOR_HLSLI
#define PH_VECTOR_HLSLI

// Premultiplied, a texel of a part of the picture. Nothing is outside of it, and
// at its edges a filter mixes that in, as it would were there texels of it.
// `at`: the part's origin, and 1 / the size of its whole texture in pixels of
// the picture.
float4 phVectorTexel(Texture2D from, SamplerState how, float4 at, float2 place)
{
    float2 uv = (place - at.xy) * at.zw;
    float2 size;
    from.GetDimensions(size.x, size.y);
    float2 inside = saturate(min(uv, 1.0 - uv) * size + 0.5);
    return from.SampleLevel(how, uv, 0) * (inside.x * inside.y);
}

#endif
