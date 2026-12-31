// The colours of a gradient (PhGradientBlock2d). A linear one goes along x from
// 0 to 1, a radial one from a circle in it to the one of radius 1 round the
// origin, an angular one once around the origin, from x on towards y.
#ifndef PH_GRADIENT2D_HLSLI
#define PH_GRADIENT2D_HLSLI

cbuffer PaintBlock : register(b0, space3)
{
    float4 rowX;  // to the gradient's places
    float4 rowY;
    float4 focal; // its middle and radius; w: the opacity
    int4 how;     // x: 0 linear, 1 radial, 2 angular, y: 0 held, 1 to and fro,
                  // 2 again and again, z: how many colours
    float4 moved; // x: how far on the colours are
    float4 at[8]; // where they are, four to each
    float4 colors[32]; // straight, a signal
};

float phGradientStop(int i)
{
    return at[i >> 2][i & 3];
}

// What the colours from one place along it to another come to, times how far
// that is; premultiplied.
float4 phGradientSum(float from, float to)
{
    float4 first = colors[0], last = colors[max(how.z, 1) - 1];
    first.a = saturate(first.a);
    last.a = saturate(last.a);
    float4 sum = float4(first.rgb * first.a, first.a) *
                 max(min(to, phGradientStop(0)) - from, 0.0);
    sum += float4(last.rgb * last.a, last.a) *
           max(to - max(from, phGradientStop(max(how.z, 1) - 1)), 0.0);
    for (int i = 1; i < how.z; ++i)
    {
        float before = phGradientStop(i - 1), after = phGradientStop(i);
        float a = max(from, before), b = min(to, after);
        if (b <= a)
            continue;
        // Between two it is as their middle.
        float4 color = lerp(colors[i - 1], colors[i],
                            ((a + b) * 0.5 - before) / (after - before));
        color.a = saturate(color.a);
        sum += float4(color.rgb * color.a, color.a) * (b - a);
    }
    return sum;
}

// Straight, a signal, and without the opacity: what a pixel shows of it, so
// that one colour that ends where another begins has no steps.
float4 phGradientColor(float2 from)
{
    float3 row = float3(from, 1.0);
    float2 place = float2(dot(rowX.xyz, row), dot(rowY.xyz, row));
    float along = place.x;
    if (how.x == 2)
        along = atan2(place.y, place.x) * 0.15915494309;
    else if (how.x == 1)
    {
        // The largest circle through here of those between the two.
        float2 out_ = place - focal.xy;
        float grows = 1.0 - focal.z;
        float a = dot(focal.xy, focal.xy) - grows * grows;
        float b = dot(out_, -focal.xy) + focal.z * grows;
        float c = dot(out_, out_) - focal.z * focal.z;
        along = abs(a) < 1e-6
                    ? (abs(b) < 1e-12 ? 0.0 : c / (2.0 * b))
                    : (b - sqrt(max(b * b - a * c, 0.0))) / a;
    }
    along -= moved.x;
    // How much of it is in a pixel.
    float2 across = float2(ddx(along), ddy(along));
    if (how.x == 2) // which jumps where it comes around
        across = float2(dot(ddx(place), float2(-place.y, place.x)),
                        dot(ddy(place), float2(-place.y, place.x))) *
                 0.15915494309 / max(dot(place, place), 1e-12);
    float wide = clamp(length(across), 1e-4, 1.0);

    bool again = how.x == 2 || how.y == 2;
    if (again)
        along = frac(along);
    else if (how.y == 1)
        along = 1.0 - abs(along - 2.0 * floor(along * 0.5) - 1.0);
    float a = along - wide * 0.5, b = along + wide * 0.5;
    float4 sum;
    if (again)
    {
        sum = phGradientSum(max(a, 0.0), min(b, 1.0));
        if (a < 0.0)
            sum += phGradientSum(a + 1.0, 1.0);
        if (b > 1.0)
            sum += phGradientSum(0.0, b - 1.0);
    }
    else
    {
        bool folds = how.y == 1;
        sum = phGradientSum(folds ? max(a, 0.0) : a, folds ? min(b, 1.0) : b);
        if (folds && a < 0.0)
            sum += phGradientSum(0.0, -a);
        if (folds && b > 1.0)
            sum += phGradientSum(2.0 - b, 1.0);
    }
    return float4(sum.rgb / max(sum.a, 1e-9), saturate(sum.a / wide));
}

#endif
