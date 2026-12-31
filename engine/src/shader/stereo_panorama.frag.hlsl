#include "environment.hlsli"

// What one eye sees all round, put together from the views it was drawn in
// (PhStereoPanorama). Each pixel is a way the head is turned, and so a place of
// the eye. The view taken nearest to there has what is seen, a little beside
// where it would be from there: how much, its distance says.
Texture2D views : register(t0, space2);
SamplerState viewsSampler : register(s0, space2);
Texture2D<float> depths : register(t1, space2);
SamplerState depthsSampler : register(s1, space2);

#define PH_MOST_RINGS 17
#define PH_MOST_STEPS 48

struct Ring
{
    float4 look;  // the eyes' share, sine and cosine of the tilt, how many
    float4 frame; // left and bottom edge, and one over the size
    float4 tile;  // the first one's place and size, in pixels
    float4 row;   // x: how many beside each other
};

cbuffer Block : register(b0, space3)
{
    float4 params;  // layout, steps, eye to the side, convergence
    float4 heights; // where the eyes begin to and have come together, and what
                    // a depth is made a distance with
    float4 clearColor;
    Ring rings[PH_MOST_RINGS];
};

struct Input
{
    float2 uv : TEXCOORD0;
    float4 position : SV_Position;
};

// Which way is to the side of one who looks along `ahead`.
float3 besideOf(float3 ahead)
{
    return float3(ahead.z, 0.0, -ahead.x);
}

// A view's edges and size a unit away, its place in the picture, and its ways.
struct View
{
    float2 start, scale;
    float2 corner, size;
    float3 beside, up, forward;
};

// Where in its tile a view has what is that way, in pixels.
float2 placeOf(View view, float3 look)
{
    const float2 seen =
        (float2(dot(look, view.beside), dot(look, view.up)) /
             max(dot(look, view.forward), 1e-6) - view.start) * view.scale;
    return clamp(float2(seen.x, 1.0 - seen.y) * view.size, 0.5,
                 view.size - 0.5);
}

// How far beyond what the view has there it is, in ones over the distance.
// `near` is one over how far along `look` it is.
float beyond(View view, float3 look, float near)
{
    const float depth =
        depths.Load(int3(int2(view.corner + placeOf(view, look)), 0));
    const float surface = depth >= 1.0 ? 0.0 : (heights.z - depth) / heights.w;
    return surface - near / max(dot(look, view.forward), 1e-6);
}

float4 main(Input input) : SV_Target
{
    bool covered;
    float3 dir = phEnvUvToDirection(input.uv, (int)params.x, covered);
    if (!covered)
        return clearColor;
    dir = normalize(dir);

    const float flatness = length(dir.xz);
    float3 ahead = flatness > 1e-6 ? float3(dir.x, 0.0, dir.z) / flatness
                                   : float3(0.0, 0.0, 1.0);
    const float share = saturate((heights.y - asin(min(abs(dir.y), 1.0))) /
                                 (heights.y - heights.x));
    const float side = params.z * share;

    // The eye turns in to what is this far that way.
    if (params.w > 0.0)
    {
        const float level = params.w * flatness;
        const float turn = clamp(side / max(level, 1e-6), -0.99, 0.99);
        const float along = sqrt(1.0 - turn * turn);
        ahead = ahead * along - besideOf(ahead) * turn;
        dir = normalize(ahead * (level * along) +
                        float3(0.0, params.w * dir.y, 0.0));
    }
    const float3 eye = besideOf(ahead) * side;

    const int steps = (int)params.y;
    const int down = steps - (int)floor(share * steps + 0.5);
    const Ring ring = rings[down == 0 || dir.y >= 0.0 ? down : steps + down];
    const float each = 2.0 * PH_ENV_PI / ring.look.w;
    float index = floor(atan2(ahead.x, ahead.z) / each + 0.5);
    index = index < 0.0 ? index + ring.look.w : index;
    index = index >= ring.look.w ? index - ring.look.w : index;

    const float turned = index * each;
    const float3 viewAhead = float3(sin(turned), 0.0, cos(turned));
    const float3 beside = besideOf(viewAhead);
    const float3 forward =
        viewAhead * ring.look.z + float3(0.0, ring.look.y, 0.0);
    const float3 up = float3(0.0, ring.look.z, 0.0) - viewAhead * ring.look.y;
    const float3 from = beside * (params.z * ring.look.x);
    const float row = floor(index / ring.row.x);
    const float2 corner =
        ring.tile.xy + float2(index - row * ring.row.x, row) * ring.tile.zw;

    // Along the line of sight, from close by to endlessly far, to the first
    // thing there is in the view. All goes by one over the distance, in even
    // steps of which the view's pixels are.
    View view;
    view.start = ring.frame.xy;
    view.scale = ring.frame.zw;
    view.corner = corner;
    view.size = ring.tile.zw;
    view.beside = beside;
    view.up = up;
    view.forward = forward;
    const float3 off = eye - from;
    const float closest = 1.0 / max(3.0 * abs(params.z), 1e-3);
    const float2 way =
        placeOf(view, dir + off * closest) - placeOf(view, dir);
    const float pixels = length(way);
    const int count = clamp((int)ceil(pixels), 1, PH_MOST_STEPS);
    float2 at = placeOf(view, dir);
    float clear = closest; // the last that nothing hides
    // Whether the one before was hidden. Not a bool: Mesa's compiler for Intel
    // (26.3) then takes none to be hidden, and nothing is moved to its place.
    int behind = 0;
    for (int i = 0; i <= count; ++i)
    {
        const float near = closest * (1.0 - (float)i / (float)count);
        const bool hidden = beyond(view, dir + off * near, near) >= 0.0;
        if (hidden && behind == 0)
        {
            float hit = near;
            float open = clear;
            for (int k = 0; k < 4; ++k)
            {
                const float middle = 0.5 * (hit + open);
                if (beyond(view, dir + off * middle, middle) >= 0.0)
                    hit = middle;
                else
                    open = middle;
            }
            const float3 look = dir + off * hit;
            // On the thing itself, or behind its edge? There the view does not
            // have what this eye sees: most like it is what is beside.
            const float deep = beyond(view, look, hit);
            if (i == 0 ||
                deep <= 0.03 * hit / max(dot(look, view.forward), 1e-6) + 1e-3)
            {
                at = placeOf(view, look);
                break;
            }
            // Off the edge, that none of the thing is in it.
            const float2 edge = placeOf(view, dir + off * open);
            const float wide = length(edge - placeOf(view, dir));
            at = clamp(edge + way * (min(wide, 1.0) / max(pixels, 1e-6)), 0.5,
                       view.size - 0.5);
        }
        behind = hidden ? 1 : 0;
        clear = near;
    }
    float width, height;
    views.GetDimensions(width, height);
    return float4(views.SampleLevel(viewsSampler,
                                    (corner + at) / float2(width, height), 0)
                      .rgb,
                  1.0);
}
