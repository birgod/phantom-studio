// The lines a view sees along, for the passes that go by its depth
// (PhFog.cpp). From the pixel rather than interpolated: a long way multiplies
// an interpolator's error.

cbuffer RayBlock : register(b0, space3)
{
    // From the eye, at the picture's middle and by how much more at its right
    // and top edge: where the line of a pixel begins, 0 metres along the
    // view, and how it goes on a metre along the view.
    float4 rayFrom, rayFromRight, rayFromUp;
    float4 rayWay, rayWayRight, rayWayUp;
    // The view's part of its target: xy the corner, zw the size, in pixels.
    float4 rayView;
    // x: how much of the fog covers where nothing is; y: how bright shafts
    // are; z: how much of the light goes on ahead; w: how far they are seen.
    float4 rayFog;
};

struct Ray
{
    float3 from; // in the world
    float3 way;
    float metresAhead; // on it for each along the view
};

Ray rayAt(float2 pixel)
{
    const float2 at = (pixel - rayView.xy) / rayView.zw * float2(2.0, -2.0)
                    + float2(-1.0, 1.0);
    Ray ray;
    ray.from = fogEye.xyz + rayFrom.xyz + rayFromRight.xyz * at.x + rayFromUp.xyz * at.y;
    const float3 way = rayWay.xyz + rayWayRight.xyz * at.x + rayWayUp.xyz * at.y;
    ray.metresAhead = length(way);
    ray.way = way / ray.metresAhead;
    return ray;
}
