#ifndef PH_CUBEFACE_HLSLI
#define PH_CUBEFACE_HLSLI

#include "tiles.hlsli"

// The six directions that see everything from a point. Mirrors PhCubeFace in
// math/PhCubeFace.cpp -- the frames have to be the same six on both sides, or a
// direction lands on a face that was rendered looking somewhere else.

#define PH_CUBE_FACE_COUNT 6

struct PhCubeFaceHit
{
    uint face;
    float2 local;        // where on the face, 0..1
    float axisDistance;  // how far along that face's normal, which is the
                         // depth the face's view sees it at
};

// Which face `dir` falls on, and where.
PhCubeFaceHit phCubeFaceOf(float3 dir)
{
    float3 a = abs(dir);

    float3 tangent, bitangent, normal;
    uint face;
    if (a.x >= a.y && a.x >= a.z)
    {
        face = dir.x >= 0.0 ? 0 : 1;
        normal = float3(dir.x >= 0.0 ? 1.0 : -1.0, 0.0, 0.0);
        tangent = float3(0.0, 0.0, dir.x >= 0.0 ? -1.0 : 1.0);
        bitangent = float3(0.0, 1.0, 0.0);
    }
    else if (a.y >= a.z)
    {
        face = dir.y >= 0.0 ? 2 : 3;
        normal = float3(0.0, dir.y >= 0.0 ? 1.0 : -1.0, 0.0);
        tangent = float3(1.0, 0.0, 0.0);
        bitangent = float3(0.0, 0.0, dir.y >= 0.0 ? 1.0 : -1.0);
    }
    else
    {
        face = dir.z >= 0.0 ? 4 : 5;
        normal = float3(0.0, 0.0, dir.z >= 0.0 ? 1.0 : -1.0);
        tangent = float3(dir.z >= 0.0 ? 1.0 : -1.0, 0.0, 0.0);
        bitangent = float3(0.0, 1.0, 0.0);
    }

    PhCubeFaceHit hit;
    hit.face = face;
    hit.axisDistance = dot(dir, normal);
    float w = max(hit.axisDistance, 1e-6);
    hit.local = float2(0.5 + 0.5 * dot(dir, tangent) / w,
                       0.5 - 0.5 * dot(dir, bitangent) / w);
    return hit;
}

// The other way round: the way to a place on a face, 1 along the face's normal.
float3 phCubeFaceWay(uint face, float2 local)
{
    const float2 at = float2(local.x * 2.0 - 1.0, 1.0 - local.y * 2.0);
    if (face < 2)
        return face == 0 ? float3(1.0, at.y, -at.x) : float3(-1.0, at.y, at.x);
    if (face < 4)
        return face == 2 ? float3(at.x, 1.0, at.y) : float3(at.x, -1.0, -at.y);
    return face == 4 ? float3(at.x, at.y, 1.0) : float3(-at.x, at.y, -1.0);
}

// Where face `face` sits in an atlas of `side` x `side` tiles.
float2 phCubeFaceTileOrigin(uint face, float side)
{
    return phTileAt((float)face, side) / side;
}

#endif // PH_CUBEFACE_HLSLI
