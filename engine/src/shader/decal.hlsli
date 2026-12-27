#ifndef PH_DECAL_HLSLI
#define PH_DECAL_HLSLI

// What decals make of a surface before it is lit (PhDecalComponent3d). They are
// among the lights, for what reaches a place is found the same way. Include
// lighting.hlsli and normal_map.hlsli before.

// A tile's pixels along an edge, and how often it is halved (PhCookieAtlas).
#define PH_DECAL_PIXELS 1024.0
#define PH_DECAL_LEVELS 5.0

struct PhDecorated
{
    float3 baseColor; // linear
    float metalness;
    float roughness;
    float3 normal;   // world space, normalized
    float3 emission; // linear
    // What is left to see of what lets light in, and of what lies on top of the
    // surface: 1 all of it.
    float inner;
    float outer;
};

// PhDecalRenderData, where a light has its shadow.
float4 phOfDecal(int i, int row) { return phOfLight(i, 64 + row * 16); }

// Of a picture in a tile, colours scaled by how much there is of them. `uv` is
// 0..1 across it; a pixel of the view is `along` of it one way, and as wide as
// a pixel of `level` is the other.
float4 phDecalPicture(float3 tile, float2 uv, float2 along, int reads, float level)
{
    // No nearer to the edge than a pixel of the smaller level: beside it is
    // another picture.
    const float rim = 0.5 * exp2(ceil(level)) / PH_DECAL_PIXELS;
    float4 sum = (float4)0.0;
    for (int k = 0; k < reads; ++k)
    {
        const float2 at = uv + along * ((k + 0.5) / reads - 0.5);
        const float4 read = cookieAtlasMap.SampleLevel(
            cookieAtlasSmp, tile.xy + clamp(at, rim, 1.0 - rim) * tile.z, level);
        sum += float4(read.rgb * read.a, read.a);
    }
    return sum / reads;
}

// `acrossPixel` and `downPixel` are how far the surface goes from this pixel to
// the next ones, or nothing where that is not known.
void phDecorate(inout PhDecorated surface, float3 worldPos, float3 acrossPixel,
                float3 downPixel)
{
    if (lightGridDepths.z < 0.5)
        return;
    const float3 bare = surface.normal;
    PhLightWalk walk = phLightsAt(worldPos);
    int i;
    while (phNextLight(walk, i))
    {
        if ((int)lightDirectionKind(i).w != PH_LIGHT_DECAL)
            continue;
        const float4x4 box = lightFrustum(i);
        const float3 at = mul(box, float4(worldPos, 1.0)).xyz;
        if (abs(at.z) >= 0.5)
            continue;
        const float2 stepX = mul((float3x3)box, acrossPixel).xy;
        const float2 stepY = mul((float3x3)box, downPixel).xy;
        // As much of the pixel as is within its sides.
        const float2 wide = max(abs(stepX) + abs(stepY), 1e-6);
        const float2 inside = saturate((0.5 - abs(at.xy)) / wide + 0.5);
        const float4 own = phOfDecal(i, 3);     // rgb=emission, w=cosine of its limit
        const float4 shares = phOfDecal(i, 2);  // x=colour, y=surface, then
                                                // z=roughness, w=metalness
        const float4 normals = phOfDecal(i, 0); // xyz=tile, w=scale
        const float4 details = phOfDecal(i, 1); // xyz=tile, w=fade
        const float facing = dot(bare, -lightDirectionKind(i).xyz);
        float there = inside.x * inside.y * saturate((facing - own.w) / 0.1);
        if (details.w > 0.0)
            there *= saturate((0.5 - abs(at.z)) / (0.5 * details.w));
        if (there <= 0.0)
            continue;

        // Read along the longer way of the pixel, as wide as the shorter is.
        const float2 uv = float2(at.x + 0.5, 0.5 - at.y);
        const float lengthX = length(stepX), lengthY = length(stepY);
        const float longer = max(lengthX, lengthY);
        const float shorter = max(min(lengthX, lengthY), longer / 4.0);
        const int reads = clamp((int)ceil(longer / max(shorter, 1e-9)), 1, 4);
        const float level = clamp(log2(max(shorter * PH_DECAL_PIXELS, 1.0)), 0.0, PH_DECAL_LEVELS);
        float2 along = lengthX > lengthY ? stepX : stepY;
        along.y = -along.y;

        const float4 tint = lightColorIntensity(i); // rgb linear, a=opacity
        float3 color = tint.rgb;
        if (lightCookieTile(i).w > 0.5)
        {
            const float4 read =
                phDecalPicture(lightCookieTile(i).xyz, uv, along, reads, level);
            const float3 shown = read.a > 0.0 ? max(read.rgb / read.a, 0.0) : (float3)0.0;
            color *= lightCookieTile(i).w > 1.5 ? shown : pow(shown, (float3)2.2);
            there *= saturate(read.a);
        }
        there *= tint.a;
        if (there <= 0.0)
            continue;

        const float painted = there * shares.x;
        surface.baseColor = lerp(surface.baseColor, color, painted);
        surface.emission = surface.emission * (1.0 - painted) +
                           own.rgb * color * there;
        surface.inner *= 1.0 - painted;

        float roughness = shares.z;
        float metalness = shares.w;
        if (details.z > 0.0)
        {
            // glTF packing, as the materials have it.
            const float4 read = phDecalPicture(details.xyz, uv, along, reads, level);
            const float3 shown = read.rgb / max(read.a, 1e-4);
            roughness *= shown.g;
            metalness *= shown.b;
        }
        const float finished = there * shares.y;
        surface.roughness = lerp(surface.roughness, roughness, finished);
        surface.metalness = lerp(surface.metalness, metalness, finished);
        surface.outer *= 1.0 - finished;

        if (normals.z > 0.0)
        {
            const float4 read = phDecalPicture(normals.xyz, uv, along, reads, level);
            float3 lean = phNormalOf(read.rgb / max(read.a, 1e-4));
            lean.xy *= normals.w;
            // The ways of the picture, laid along the surface as it is by now.
            const float3 N = surface.normal;
            float3 right = box[0].xyz - N * dot(box[0].xyz, N);
            float3 up = box[1].xyz - N * dot(box[1].xyz, N);
            right /= max(length(right), 1e-6);
            up /= max(length(up), 1e-6);
            const float3 leant = right * lean.x + up * lean.y + N * max(lean.z, 0.0);
            surface.normal = normalize(N * (1.0 - there) + leant * (there / max(length(leant), 1e-6)) + N * 1e-5);
        }
    }
}

#endif // PH_DECAL_HLSLI
