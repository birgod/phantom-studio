#ifndef PH_VIEW_SPOT_HLSLI
#define PH_VIEW_SPOT_HLSLI

// A view, for what finds a point of the world in a picture of it.
struct PhSpotView
{
    float4 rows[4]; // the world to x, y and w of the view, and to metres
    float4 area;    // where in the picture it is, and how large, in pixels
};

// Where in the view a point is, from its corner at the top; z=w.
float3 phSpotOf(PhSpotView view, float3 world)
{
    const float4 at = float4(world, 1.0);
    const float w = dot(view.rows[2], at);
    return float3(0.5 + 0.5 * dot(view.rows[0], at) / w,
                  0.5 - 0.5 * dot(view.rows[1], at) / w, w);
}

// How many pixels a metre across the view is, `apart` metres behind where it
// has `w`.
float phPixelsPerMetre(PhSpotView view, float w, float apart)
{
    return length(view.rows[1].xyz) * 0.5 * view.area.w /
           (w + length(view.rows[2].xyz) * apart);
}

#endif // PH_VIEW_SPOT_HLSLI
