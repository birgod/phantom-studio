// Between a picture's signal and the engine's linear light: core/PhColorSpace's
// formulas, which the tests hold these to. Linear light is on BT.709 primaries,
// 1.0 being reference white (203 cd/m2); HLG is shown as on BT.2100's 1000
// cd/m2 reference display.
//
// Transfers and primaries by number, as PhColorTransfer / PhColorPrimaries
// order them.

#ifndef PH_COLORSPACE_HLSLI
#define PH_COLORSPACE_HLSLI

#define PH_TRANSFER_SDR 0
#define PH_TRANSFER_LINEAR 1
#define PH_TRANSFER_PQ 2
#define PH_TRANSFER_HLG 3

#define PH_PRIMARIES_BT709 0
#define PH_PRIMARIES_BT2020 1

static const float kReferenceWhiteNits = 203.0;
static const float kHlgDisplayPeakNits = 1000.0;

float3 pqToNits(float3 signal)
{
    const float m1 = 2610.0 / 16384.0;
    const float m2 = 2523.0 / 4096.0 * 128.0;
    const float c1 = 3424.0 / 4096.0;
    const float c2 = 2413.0 / 4096.0 * 32.0;
    const float c3 = 2392.0 / 4096.0 * 32.0;
    float3 e = pow(saturate(signal), 1.0 / m2);
    return pow(max(e - c1, 0.0) / (c2 - c3 * e), 1.0 / m1) * 10000.0;
}

float3 nitsToPq(float3 nits)
{
    const float m1 = 2610.0 / 16384.0;
    const float m2 = 2523.0 / 4096.0 * 128.0;
    const float c1 = 3424.0 / 4096.0;
    const float c2 = 2413.0 / 4096.0 * 32.0;
    const float c3 = 2392.0 / 4096.0 * 32.0;
    float3 y = pow(clamp(nits, 0.0, 10000.0) / 10000.0, m1);
    return pow((c1 + c2 * y) / (1.0 + c3 * y), m2);
}

static const float kHlgA = 0.17883277;
static const float kHlgB = 0.28466892;
static const float kHlgC = 0.55991073;

float3 hlgToScene(float3 signal)
{
    float3 e = saturate(signal);
    // select(), not ?: -- HLSL 2021 no longer picks per component with it.
    return select(e <= 0.5, e * e / 3.0, (exp((e - kHlgC) / kHlgA) + kHlgB) / 12.0);
}

float3 sceneToHlg(float3 scene)
{
    float3 e = saturate(scene);
    // max() keeps log's argument positive in the component not picked.
    return select(e <= 1.0 / 12.0, sqrt(3.0 * e),
                  kHlgA * log(max(12.0 * e - kHlgB, 1e-6)) + kHlgC);
}

float luminanceOf(float3 rgb, int primaries)
{
    return primaries == PH_PRIMARIES_BT2020
               ? dot(rgb, float3(0.2627, 0.6780, 0.0593))
               : dot(rgb, float3(0.2126, 0.7152, 0.0722));
}

float3 bt2020ToBt709(float3 rgb)
{
    return float3(dot(float3(1.6604910, -0.5876411, -0.0728499), rgb),
                  dot(float3(-0.1245505, 1.1328999, -0.0083494), rgb),
                  dot(float3(-0.0181508, -0.1005789, 1.1187297), rgb));
}

float3 bt709ToBt2020(float3 rgb)
{
    return float3(dot(float3(0.6274040, 0.3292820, 0.0433136), rgb),
                  dot(float3(0.0690970, 0.9195400, 0.0113612), rgb),
                  dot(float3(0.0163916, 0.0880132, 0.8955950), rgb));
}

// A signal's RGB as linear light (BT.709, 1.0 = reference white).
float3 signalToLinear(float3 signal, int transfer, int primaries)
{
    float3 light;
    if (transfer == PH_TRANSFER_SDR)
        light = sign(signal) * pow(abs(signal), 2.2);
    else if (transfer == PH_TRANSFER_PQ)
        light = pqToNits(signal) / kReferenceWhiteNits;
    else if (transfer == PH_TRANSFER_HLG)
    {
        float3 scene = hlgToScene(signal);
        float ys = max(luminanceOf(scene, primaries), 0.0);
        light = scene * (kHlgDisplayPeakNits * pow(ys, 0.2) / kReferenceWhiteNits);
    }
    else
        light = signal;
    return primaries == PH_PRIMARIES_BT2020 ? bt2020ToBt709(light) : light;
}

// Linear light as a signal: the inverse of signalToLinear. (No parameter is
// called "linear": that is an interpolation modifier in HLSL.)
float3 linearToSignal(float3 rgb, int transfer, int primaries)
{
    float3 light = primaries == PH_PRIMARIES_BT2020 ? bt709ToBt2020(rgb) : rgb;
    if (transfer == PH_TRANSFER_SDR)
        return sign(light) * pow(abs(light), 1.0 / 2.2);
    if (transfer == PH_TRANSFER_PQ)
        return nitsToPq(light * kReferenceWhiteNits);
    if (transfer == PH_TRANSFER_HLG)
    {
        float3 display = clamp(light * kReferenceWhiteNits, 0.0, kHlgDisplayPeakNits);
        float yd = max(luminanceOf(display, primaries), 0.0) / kHlgDisplayPeakNits;
        if (yd <= 0.0)
            return (float3)0.0;
        float ys = pow(yd, 1.0 / 1.2);
        return sceneToHlg(display / (kHlgDisplayPeakNits * pow(ys, 0.2)));
    }
    return light;
}

// HDR linear light fitted into SDR's 0-1, still linear: unchanged up to 0.75,
// then an exponential approach to white with the slope kept at the knee.
// Scales by the brightest channel so hues hold.
float3 toneMapToSdr(float3 light)
{
    const float knee = 0.75;
    float3 rgb = max(light, 0.0);
    float peak = max(rgb.r, max(rgb.g, rgb.b));
    if (peak <= knee)
        return rgb;
    float rolled = knee + (1.0 - knee) * (1.0 - exp(-(peak - knee) / (1.0 - knee)));
    return rgb * (rolled / peak);
}

#endif
