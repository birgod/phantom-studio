#ifndef PH_HAIR_HLSLI
#define PH_HAIR_HLSLI

// How a strand of hair scatters light, as MaterialX's chiang_hair_bsdf has it
// (Chiang et al. 2016): what its surface mirrors (R), what goes through it (TT),
// what comes back out of it (TRT), and the rest.
//
// The formulas and their numbers are those of MaterialX's
// mx_chiang_hair_bsdf.glsl (Apache-2.0).

static const float kHairPi = 3.14159265359;

struct PhHair
{
    float3 absorption;
    float ior;
    // The variance along it, and the scale of the logistic around it.
    float2 roughnessR;
    float2 roughnessTT;
    float2 roughnessTRT;
    float cuticleAngle; // 0.5: none
    float3 tintR;
};

// chiang_hair_absorption_from_color
float3 phHairAbsorption(float3 color, float around)
{
    const float b2 = around * around, b4 = b2 * b2;
    const float factor = 5.969 - 0.215 * around + 2.532 * b2 - 10.73 * b2 * around +
                         5.574 * b4 + 0.245 * b4 * around;
    const float3 sigma = log(clamp(color, 0.001, 1.0)) / factor;
    return sigma * sigma;
}

// chiang_hair_roughness
void phHairRoughness(float along, float around, inout PhHair hair)
{
    const float lr = clamp(along, 0.001, 1.0), ar = clamp(around, 0.001, 1.0);
    float v = 0.726 * lr + 0.812 * lr * lr + 3.7 * pow(lr, 20.0);
    v *= v;
    const float s = 0.265 * ar + 1.194 * ar * ar + 5.372 * pow(ar, 22.0);
    hair.roughnessR = clamp(float2(v, s), 0.001, 1.0);
    hair.roughnessTT = clamp(float2(v * 0.25, s), 0.001, 1.0);
    hair.roughnessTRT = clamp(float2(v * 4.0, s), 0.001, 1.0);
}

float phHairOther(float x) { return sqrt(max(1.0 - x * x, 0.0)); }

// The logarithm of the modified Bessel function of order 0 (Abramowitz and
// Stegun 9.8.1 and 9.8.2), which MaterialX sums up.
float phHairLogI0(float x)
{
    if (x < 3.75)
    {
        const float t = x * x / 14.0625;
        return log(1.0 + t * (3.5156229 + t * (3.0899424 + t * (1.2067492 +
                   t * (0.2659732 + t * (0.0360768 + t * 0.0045813))))));
    }
    const float t = 3.75 / x;
    return x - 0.5 * log(x) +
           log(0.39894228 + t * (0.01328592 + t * (0.00225319 + t * (-0.00157565 +
               t * (0.00916281 + t * (-0.02057706 + t * (0.02635537 +
               t * (-0.01647633 + t * 0.00392377))))))));
}

float phHairLogisticUpTo(float x, float s) { return 1.0 / (1.0 + exp(-x / s)); }

// All of it that hangs on no light: a strand along X that faces along N there,
// seen from V.
struct PhHairSeen
{
    float3 X, Y, N;
    float sinO, cosO;
    float x2, y2;
    float3 parts[4]; // how much of it goes each way, and is left of it
    float4 tilted;   // by the scales, of the first two: sine and cosine
    float2 tiltedLast;
    float3 whole;    // of each roughness: the logarithm of what all of it
                     // comes to
    float3 variance; // and 1 by how wide it is along
    float3 off; // where around each goes
    float scale, cut;
};

PhHairSeen phHairFrom(PhHair hair, float3 N, float3 X, float3 V)
{
    PhHairSeen seen;
    seen.N = N;
    seen.X = X = normalize(X - N * dot(X, N));
    seen.Y = cross(N, X);
    const float sinO = clamp(dot(V, X), -1.0, 1.0);
    const float cosO = phHairOther(sinO);
    seen.sinO = sinO;
    seen.cosO = cosO;
    seen.y2 = dot(V, N);
    seen.x2 = dot(V, seen.Y);

    const float3 flat = normalize(V - X * sinO);
    const float cosGammaO = clamp(dot(N, flat), -1.0, 1.0);
    const float sinGammaO = dot(flat, seen.Y) > 0.0 ? -phHairOther(cosGammaO)
                                                    : phHairOther(cosGammaO);
    const float gammaO = asin(sinGammaO);
    const float cosT = phHairOther(sinO / hair.ior);
    const float etaP = sqrt(max(hair.ior * hair.ior - sinO * sinO, 0.0)) / max(cosO, 1e-4);
    const float sinGammaT = clamp(sinGammaO / etaP, -1.0, 1.0);
    const float gammaT = asin(sinGammaT);

    const float cosine = max(cosO * cosGammaO, 0.0);
    const float g = sqrt(hair.ior * hair.ior + cosine * cosine - 1.0);
    const float gc = g + cosine, cg = g - cosine;
    const float away = (gc * cosine - 1.0) / (cg * cosine + 1.0);
    const float f = min(0.5 * (cg * cg) / max(gc * gc, 1e-8) * (1.0 + away * away), 1.0);
    const float3 T = exp(-hair.absorption * (2.0 * phHairOther(sinGammaT) / max(cosT, 1e-4)));
    seen.parts[0] = f * hair.tintR;
    seen.parts[1] = (1.0 - f) * (1.0 - f) * T;
    seen.parts[2] = seen.parts[1] * T * f;
    seen.parts[3] = seen.parts[2] * T * f / (1.0 - T * f);

    const float alpha = hair.cuticleAngle * kHairPi - 0.5 * kHairPi;
    sincos(2.0 * alpha, seen.tilted.x, seen.tilted.y);
    sincos(-alpha, seen.tilted.z, seen.tilted.w);
    sincos(-4.0 * alpha, seen.tiltedLast.x, seen.tiltedLast.y);
    const float3 v = float3(hair.roughnessR.x, hair.roughnessTT.x, hair.roughnessTRT.x);
    seen.variance = 1.0 / v;
    // log(2 v sinh(1 / v)), for a small v as well.
    seen.whole = 1.0 / v + log(v * (1.0 - exp(-2.0 / v)));
    seen.off = float3(-2.0 * gammaO, 2.0 * gammaT - 2.0 * gammaO + kHairPi,
                      4.0 * gammaT - 2.0 * gammaO + 2.0 * kHairPi);
    // The same around for all.
    seen.scale = hair.roughnessR.y * 0.626657;
    seen.cut = 1.0 / (seen.scale * (phHairLogisticUpTo(kHairPi, seen.scale) -
                                    phHairLogisticUpTo(-kHairPi, seen.scale)));
    return seen;
}

// Mp, of the roughness `k`.
float phHairAlong(PhHairSeen seen, int k, float sinI, float cosI)
{
    return exp(phHairLogI0(max(seen.cosO * cosI * seen.variance[k], 0.0)) -
               seen.sinO * sinI * seen.variance[k] - seen.whole[k]);
}

// Of the light from `L` what goes to the eye. All of it over all ways comes to 1
// for a strand that is clear.
float3 phHairScatter(PhHairSeen seen, float3 L)
{
    const float sinI = clamp(dot(L, seen.X), -1.0, 1.0);
    const float cosI = phHairOther(sinI);
    const float y1 = dot(L, seen.N), x1 = dot(L, seen.Y);
    const float phi = atan2(y1 * seen.x2 - seen.y2 * x1, x1 * seen.x2 + y1 * seen.y2);

    // Np
    float3 off = phi - seen.off;
    off -= 2.0 * kHairPi * floor(off / (2.0 * kHairPi) + 0.5);
    const float3 f = exp(-abs(off) / seen.scale);
    const float3 around = f / ((1.0 + f) * (1.0 + f)) * seen.cut;

    const float2 tilt[3] = {seen.tilted.xy, seen.tilted.zw, seen.tiltedLast};
    float3 all = 0.0;
    for (int i = 0; i < 3; ++i)
        all += seen.parts[i] *
               (phHairAlong(seen, i, sinI * tilt[i].y + cosI * tilt[i].x,
                            cosI * tilt[i].y - sinI * tilt[i].x) *
                around[i]);
    all += seen.parts[3] * (phHairAlong(seen, 2, sinI, cosI) * 0.5 / kHairPi);
    return max(all, 0.0);
}

#endif // PH_HAIR_HLSLI
