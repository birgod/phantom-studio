#ifndef PH_DEPTHMAP_HLSLI
#define PH_DEPTHMAP_HLSLI

#include "cubeface.hlsli"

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

// A projector's lens. A rasterizer draws a straight frustum, so a projector
// whose lens bends has its frustum drawn wider than its picture, and where a
// point falls in that is bent to the picture's pixel that lands there: the
// same Brown-Conrady PhCameraIntrinsics::distort works, written twice since
// HLSL and C++ share no code (PhProjectorLensRenderTest holds them together).
//
//   frame    the wider frame in ideal coordinates: left, top, width, height.
//            Zero width: the lens bends nothing, and `local` is the picture.
//   pixel    ideal -> the picture's 0..1: fx / w, fy / h, (cx + .5) / w,
//            (cy + .5) / h
//   radial   k1 k2 p1 p2
//   rational k3 k4 k5 k6
//
// `local` is where the point fell in the frustum, 0..1, y down. False when no
// pixel of the picture lands there.
bool phBendToPicture(float2 local, float4 frame, float4 pixel, float4 radial,
    float4 rational, out float2 picture)
{
    picture = local;
    if (frame.z <= 0.0)
        return true;
    float2 p = frame.xy + local * frame.zw;
    float r2 = dot(p, p);
    float r4 = r2 * r2;
    float r6 = r4 * r2;
    float bend = (1.0 + radial.x * r2 + radial.y * r4 + rational.x * r6) /
                 (1.0 + rational.y * r2 + rational.z * r4 + rational.w * r6);
    float2 bent = p * bend + float2(
        2.0 * radial.z * p.x * p.y + radial.w * (r2 + 2.0 * p.x * p.x),
        radial.z * (r2 + 2.0 * p.y * p.y) + 2.0 * radial.w * p.x * p.y);
    picture = bent * pixel.xy + pixel.zw;
    return all(picture >= 0.0) && all(picture <= 1.0);
}

// Keeps a filter tap inside its own tile. The neighbouring tile holds another
// viewpoint's map, and reading that would occlude with entirely unrelated
// geometry.
float2 phDepthMapClamp(float2 uv, float3 tile, float texel)
{
    return clamp(uv, tile.xy + texel, tile.xy + tile.z - texel);
}

// The near plane a map covering every direction is rendered with, as a fraction
// of its range. Matches phPointShadowNear in PhLighting3d.hpp: both sides work
// out the depth to compare, so both need the same near plane.
#define PH_CUBE_DEPTH_NEAR_RATIO 0.005

// Looking a point up in a map that covers every direction -- six views in six
// consecutive tiles, starting at `firstTile`.
//
// `offset` is the point relative to the viewpoint. Taking everything as
// arguments rather than reading a uniform block is what lets both the shading
// (for a point light or a panoramic projector) and the decal pass use it.
//
// The depth to compare is closed form: ndc.z = f/(f-n) * (1 - n/w), where w is
// the distance along the face's axis. That is the perspective matrix in
// PhProjection3d, written out, so no matrix has to be carried per face.
PhDepthMapLookup phCubeDepthMapLookup(float3 offset, float range,
    float3 firstTile, float side)
{
    PhDepthMapLookup result;
    result.uv = float2(0.0, 0.0);
    result.local = float2(0.0, 0.0);
    result.depth = 0.0;
    result.inside = false;

    PhCubeFaceHit hit = phCubeFaceOf(offset);
    float w = hit.axisDistance;
    if (w <= 1e-6)
        return result;

    float farPlane = max(range, 0.01);
    float nearPlane = farPlane * PH_CUBE_DEPTH_NEAR_RATIO;
    if (w >= farPlane)
        return result;

    result.local = hit.local;
    result.depth = (farPlane / (farPlane - nearPlane)) * (1.0 - nearPlane / w);

    // Face k sits k tiles on from the first, which is what the viewpoint's own
    // rectangle names. Stepping in tile indices rather than carrying six
    // rectangles is why the atlas's width has to be passed in.
    float extent = firstTile.z;
    float safeSide = max(side, 1.0);
    float firstIndex = round(firstTile.y / extent) * safeSide +
                       round(firstTile.x / extent);
    float index = firstIndex + (float)hit.face;
    float2 origin =
        float2(fmod(index, safeSide), floor(index / safeSide)) * extent;

    result.uv = origin + result.local * extent;
    result.inside = true;
    return result;
}

#endif // PH_DEPTHMAP_HLSLI
