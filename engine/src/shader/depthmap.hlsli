#ifndef PH_DEPTHMAP_HLSLI
#define PH_DEPTHMAP_HLSLI

// Looking a world point up in a depth map packed into a tile of the shadow
// atlas. Lights and projectors ask the same question of the same texture -- can
// this viewpoint see this point -- so they ask it with the same code.
//
// No sampler is declared here: which register the atlas lands on depends on how
// many maps the including shader declares before it, so each one binds it and
// passes it in.

struct PhDepthMapLookup
{
    float2 uv;    // where to sample, in atlas space
    // The same place within the viewpoint's own frame, 0..1. This is what a
    // projector samples its image with -- the image is the projector's, not the
    // atlas's, so it is not tiled.
    float2 local;
    float depth;  // the point's own depth, to compare against the map
    bool inside;  // false when the viewpoint's map does not cover the point
};

// From a point already in the viewpoint's clip space. The projector pass has
// this interpolated from its vertex shader, so it does not redo the transform.
// `tile` is xy = the tile's origin in uv, z = its extent.
PhDepthMapLookup phDepthMapFromClip(float4 clip, float3 tile)
{
    PhDepthMapLookup result;
    result.uv = float2(0.0, 0.0);
    result.local = float2(0.0, 0.0);
    result.depth = 0.0;
    result.inside = false;

    if (clip.w <= 0.0)
        return result;

    float3 ndc = clip.xyz / clip.w;
    if (ndc.x < -1.0 || ndc.x > 1.0 || ndc.y < -1.0 || ndc.y > 1.0 ||
        ndc.z < 0.0 || ndc.z > 1.0)
        return result;

    result.local = float2(ndc.x * 0.5 + 0.5, 0.5 - ndc.y * 0.5);
    result.uv = tile.xy + result.local * tile.z;
    result.depth = ndc.z;
    result.inside = true;
    return result;
}

// From a world point. The surface shaders shade many lights per pixel and hold
// only the world position, so they transform here.
PhDepthMapLookup phDepthMapProject(float4x4 viewProjection, float3 worldPos,
    float3 tile)
{
    return phDepthMapFromClip(mul(viewProjection, float4(worldPos, 1.0)), tile);
}

// Keeps a filter tap inside its own tile. The neighbouring tile holds another
// viewpoint's map, and reading that would occlude with entirely unrelated
// geometry.
float2 phDepthMapClamp(float2 uv, float3 tile, float texel)
{
    return clamp(uv, tile.xy + texel, tile.xy + tile.z - texel);
}

#endif // PH_DEPTHMAP_HLSLI
