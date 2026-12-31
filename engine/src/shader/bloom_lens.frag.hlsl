// What a lens makes of a picture's bright parts (PhBloom), one shader each:
//   PH_BLOOM_FLARE  what its glasses mirror to and fro: ghosts and a ring
//   PH_BLOOM_RAY    a step of a ray that starts at every bright point
//   PH_BLOOM_WHOLE  all of the light, and what is on the lens lit up by it
// The first is Chapman's (Pseudo Lens Flare, 2017).

Texture2D sourceMap : register(t0, space2);
SamplerState sourceSmp : register(s0, space2);

cbuffer LensLightBlock : register(b0, space3)
{
    // Flare: x how bright, y ghosts, z from one to the next, w the ring's
    // radius. Ray: xy towards where the light is, in uv, z what is left after
    // each, w times all of it. Whole: rgb the bloom's strength.
    float4 shape;
    // Flare: x width for a height. Whole: x how much the dirt adds, y 1 where
    // its texture holds light.
    float4 more;
};

struct Input
{
    float2 uv : TEXCOORD0;
};

#if defined(PH_BLOOM_FLARE)
// How far apart red and blue land.
static const float kApart = 0.006;

// Of the bright parts, with nothing outside the picture.
float3 brightAt(float2 uv, float2 outwards)
{
    const float2 inside = smoothstep(0.0, 0.02, uv) * smoothstep(0.0, 0.02, 1.0 - uv);
    const float2 apart = outwards * kApart;
    return float3(sourceMap.SampleLevel(sourceSmp, uv + apart, 0.0).r,
                  sourceMap.SampleLevel(sourceSmp, uv, 0.0).g,
                  sourceMap.SampleLevel(sourceSmp, uv - apart, 0.0).b) *
           (inside.x * inside.y);
}

float4 main(Input input) : SV_Target
{
    // A ghost is the picture seen the other way round, through the middle.
    const float2 uv = 1.0 - input.uv;
    const float2 toMiddle = 0.5 - uv;
    const float2 outwards = toMiddle / max(length(toMiddle), 1e-4);
    float3 light = 0.0;
    const int ghosts = (int)shape.y;
    for (int i = 0; i < ghosts; ++i) {
        const float2 at = uv + toMiddle * (shape.z * i);
        // Only of what is near the middle: light from the side does not get to
        // the glass behind.
        const float weight = 1.0 - smoothstep(0.0, 0.75, length(at - 0.5));
        light += brightAt(at, outwards) * weight;
    }
    if (ghosts > 0)
        light /= ghosts;

    if (shape.w > 0.0) {
        const float2 square = float2(more.x, 1.0);
        const float2 from = (input.uv - 0.5) * square;
        const float away = max(length(from), 1e-4);
        // Of every light a ring as far from the middle, thickest at its own side.
        const float2 way = -from / away;
        const float ring = saturate(1.0 - abs(away - shape.w) / 0.1);
        light += brightAt(input.uv + way * shape.w / square, way) *
                 (ring * ring * (3.0 - 2.0 * ring));
    }
    return float4(light * shape.x, 1.0);
}

#elif defined(PH_BLOOM_RAY)
float4 main(Input input) : SV_Target
{
    float3 light = 0.0;
    float left = 1.0;
    [unroll]
    for (int i = 0; i < 8; ++i) {
        const float2 at = input.uv + shape.xy * i;
        const bool inside = all(at == saturate(at));
        if (inside)
            light += sourceMap.SampleLevel(sourceSmp, at, 0.0).rgb * left;
        left *= shape.z;
    }
    return float4(light * shape.w, 1.0);
}

#else // PH_BLOOM_WHOLE
Texture2D lensMap : register(t1, space2);
SamplerState lensSmp : register(s1, space2);
Texture2D dirtMap : register(t2, space2);
SamplerState dirtSmp : register(s2, space2);

float4 main(Input input) : SV_Target
{
    float3 light = sourceMap.SampleLevel(sourceSmp, input.uv, 0.0).rgb * shape.rgb +
                   lensMap.SampleLevel(lensSmp, input.uv, 0.0).rgb;
    if (more.x > 0.0) {
        float3 dirt = max(dirtMap.SampleLevel(dirtSmp, input.uv, 0.0).rgb, 0.0);
        if (more.y < 0.5)
            dirt = pow(dirt, 2.2);
        light += light * dirt * more.x;
    }
    return float4(light, 1.0);
}
#endif
