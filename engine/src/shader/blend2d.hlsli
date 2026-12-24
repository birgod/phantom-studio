#ifndef PH_BLEND2D_HLSLI
#define PH_BLEND2D_HLSLI

// The colour a blend (PhVectorCanvas2d::Blend) makes of what is drawn, `s`, and
// what is under it, `d`: both straight, 0 to 1. As the W3C's Compositing and
// Blending defines them.
float lightness(float3 c)
{
    return dot(c, float3(0.3, 0.59, 0.11));
}

float3 withLightness(float3 c, float to)
{
    c += to - lightness(c);
    float l = lightness(c), least = min(c.r, min(c.g, c.b)),
          most = max(c.r, max(c.g, c.b));
    if (least < 0.0)
        c = l + (c - l) * l / max(l - least, 1e-6);
    if (most > 1.0)
        c = l + (c - l) * (1.0 - l) / max(most - l, 1e-6);
    return c;
}

float saturationOf(float3 c)
{
    return max(c.r, max(c.g, c.b)) - min(c.r, min(c.g, c.b));
}

float3 withSaturation(float3 c, float to)
{
    float least = min(c.r, min(c.g, c.b)), range = saturationOf(c);
    return range > 0.0 ? (c - least) / range * to : 0.0;
}

float3 hardLight(float3 s, float3 d)
{
    return select(s <= 0.5, 2.0 * s * d, 1.0 - 2.0 * (1.0 - s) * (1.0 - d));
}

float3 softLight(float3 s, float3 d)
{
    float3 to = select(d <= 0.25, ((16.0 * d - 12.0) * d + 4.0) * d, sqrt(d));
    return select(s <= 0.5, d - (1.0 - 2.0 * s) * d * (1.0 - d),
                  d + (2.0 * s - 1.0) * (to - d));
}

float3 blended(int how, float3 s, float3 d)
{
    switch (how)
    {
    case 1: return s * d;
    case 2: return s + d - s * d;
    case 3: return hardLight(d, s);
    case 4: return min(s, d);
    case 5: return max(s, d);
    case 6: return select(d <= 0.0, 0.0, min(d / max(1.0 - s, 1e-6), 1.0));
    case 7: return select(d >= 1.0, 1.0, 1.0 - min((1.0 - d) / max(s, 1e-6), 1.0));
    case 8: return hardLight(s, d);
    case 9: return softLight(s, d);
    case 10: return abs(s - d);
    case 11: return s + d - 2.0 * s * d;
    case 12: return withLightness(withSaturation(s, saturationOf(d)), lightness(d));
    case 13: return withLightness(withSaturation(d, saturationOf(s)), lightness(d));
    case 14: return withLightness(s, lightness(d));
    case 15: return withLightness(d, lightness(s));
    case 17: return select(s + d >= 1.0, 1.0, 0.0);
    default: return s;
    }
}

// What a texture holds as a signal, and back: `isLight` where that is linear
// light. Unclipped both ways.
float3 heldToSignal(float3 color, bool isLight)
{
    return isLight ? pow(max(color, 0.0), 1.0 / 2.2) : color;
}

float3 signalToHeld(float3 signal, bool isLight)
{
    return isLight ? pow(max(signal, 0.0), 2.2) : signal;
}

// blended() of what textures hold. Blends are about what the eye sees, so they
// work on the signal. Light above white is beyond most of them: it is kept as it
// was.
float3 blendedHeld(int how, float3 s, float3 d, bool isLight)
{
    s = heldToSignal(s, isLight);
    d = heldToSignal(d, isLight);
    float3 result;
    switch (how)
    {
    case 1:
    case 4:
    case 5:
    case 10:
        result = blended(how, s, d);
        break;
    case 2:
        result = s + d - saturate(s) * saturate(d);
        break;
    default:
        result = blended(how, saturate(s), saturate(d)) + max(d - 1.0, 0.0);
        break;
    }
    return signalToHeld(result, isLight);
}

#endif
