// Curves that fit a scene's light into what a display shows, beside the plain
// ones tonemap.frag.hlsl has itself. Each takes linear light on BT.709's
// primaries, exposed, and gives the same within 0..1.
//
// toneMapGt7 follows Polyphony Digital's sample code and toneMapAgx's curve
// Benjamin Wrensch's, both under the MIT licence:
//
//   Copyright (c) 2025 Polyphony Digital Inc.
//   Copyright (c) 2024 Missing Deadlines (Benjamin Wrensch)
//
//   Permission is hereby granted, free of charge, to any person obtaining a
//   copy of this software and associated documentation files (the "Software"),
//   to deal in the Software without restriction, including without limitation
//   the rights to use, copy, modify, merge, publish, distribute, sublicense,
//   and/or sell copies of the Software, and to permit persons to whom the
//   Software is furnished to do so, subject to the following conditions:
//
//   The above copyright notice and this permission notice shall be included in
//   all copies or substantial portions of the Software.
//
//   THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR
//   IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY,
//   FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT. IN NO EVENT SHALL THE
//   AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER
//   LIABILITY, WHETHER IN AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING
//   FROM, OUT OF OR IN CONNECTION WITH THE SOFTWARE OR THE USE OR OTHER
//   DEALINGS IN THE SOFTWARE.

#ifndef PH_TONEMAP_CURVES_HLSLI
#define PH_TONEMAP_CURVES_HLSLI

#include "colorspace.hlsli"

// Khronos' PBR Neutral: a surface's colour comes out as it is, and only what is
// brighter than a white wall is rolled off, towards white. For what must look
// as it does in the hand, a product or a brand's colour.
float3 toneMapNeutral(float3 color)
{
    const float start = 0.8 - 0.04;
    const float desaturation = 0.15;
    color = max(color, 0.0);
    // What a surface of an ordinary index mirrors head on is taken off again:
    // that is what makes its colour paler than its base colour.
    const float least = min(color.r, min(color.g, color.b));
    color -= least < 0.08 ? least - 6.25 * least * least : 0.04;
    const float peak = max(color.r, max(color.g, color.b));
    if (peak < start)
        return color;
    const float d = 1.0 - start;
    const float rolled = 1.0 - d * d / (peak + d - start);
    color *= rolled / peak;
    const float g = 1.0 - 1.0 / (desaturation * (peak - rolled) + 1.0);
    return lerp(color, (float3)rolled, g);
}

// Troy Sobotka's AgX, as Blender has it on BT.2020's primaries: the brighter a
// colour the paler, the way film does it, so that a saturated lamp ends in white
// and not in a flat patch of its hue. The curve is Benjamin Wrensch's fit.
// `look`: 0 as it is, 1 golden, 2 punchy (each an ASC CDL and a saturation).
float3 toneMapAgx(float3 color, int look)
{
    const float kDarkest = -12.47393;  // stops, ten below middle grey
    const float kBrightest = 4.026069; // and six and a half above
    color = max(bt709ToBt2020(color), 0.0);
    color = float3(
        dot(float3(0.856627153315983, 0.0951212405381588, 0.0482516061458583), color),
        dot(float3(0.137318972929847, 0.761241990602591, 0.101439036467562), color),
        dot(float3(0.11189821299995, 0.0767994186031903, 0.811302368396859), color));
    const float3 x = saturate((log2(max(color, 1e-10)) - kDarkest) / (kBrightest - kDarkest));
    const float3 x2 = x * x;
    const float3 x4 = x2 * x2;
    const float3 x6 = x4 * x2;
    float3 seen = -17.86 * x6 * x + 78.01 * x6 - 126.7 * x4 * x + 92.06 * x4 -
                  28.72 * x2 * x + 4.361 * x2 - 0.1718 * x + 0.002857;
    if (look != 0) {
        const bool golden = look == 1;
        const float luma = dot(seen, float3(0.2126, 0.7152, 0.0722));
        const float3 slope = golden ? float3(1.0, 0.9, 0.5) : (float3)1.0;
        seen = pow(max(seen * slope, 0.0), golden ? 0.8 : 1.35);
        seen = luma + (golden ? 1.3 : 1.4) * (seen - luma);
    }
    seen = float3(
        dot(float3(1.127100582, -0.110606643, -0.016493939), seen),
        dot(float3(-0.141329763, 1.157823702, -0.016493939), seen),
        dot(float3(-0.141329763, -0.110606643, 1.251936407), seen));
    return saturate(bt2020ToBt709(pow(max(seen, 0.0), 2.2)));
}

// BT.2100's ICtCp of BT.2020 light in cd/m2, and back.
float3 nitsToIctcp(float3 nits)
{
    const float3 lms = nitsToPq(
        float3(dot(float3(1688.0, 2146.0, 262.0), nits), dot(float3(683.0, 2951.0, 462.0), nits),
               dot(float3(99.0, 309.0, 3688.0), nits)) / 4096.0);
    return float3(0.5 * (lms.x + lms.y),
                  dot(float3(6610.0, -13613.0, 7003.0), lms) / 4096.0,
                  dot(float3(17933.0, -17390.0, -543.0), lms) / 4096.0);
}

float3 ictcpToNits(float3 color)
{
    const float3 lms = pqToNits(
        float3(color.x + 0.00860903703793281 * color.y + 0.11102962500302593 * color.z,
               color.x - 0.00860903703793281 * color.y - 0.11102962500302593 * color.z,
               color.x + 0.5600313357106791 * color.y - 0.32062717498731885 * color.z));
    return max(float3(dot(float3(3.4366066943330784, -2.5064521186562697, 0.06984542432319149), lms),
                      dot(float3(-0.7913295555989289, 1.983600451792291, -0.192270896193362), lms),
                      dot(float3(-0.0259498996905927, -0.0989137147117265, 1.1248636144023192), lms)),
               0.0);
}

// Gran Turismo 7's (Yasutomi, Suzuki and Uchimura, SIGGRAPH 2025), for a display
// whose white is 250 cd/m2: a toe, a straight middle and a shoulder for each
// channel, mixed with the same in ICtCp, where the hue stays. An exposed 1 is
// that white, which leaves middle grey where the other curves have it.
static const float kGt7White = 2.5; // in hundreds of cd/m2

float3 gt7Curve(float3 x)
{
    const float kMiddle = 0.538;
    const float kStraight = 0.444;
    const float kToe = 1.28;
    const float k = (kStraight - 1.0) / (0.25 - 1.0);
    const float3 straight = smoothstep(0.0, kMiddle, x);
    const float3 low = lerp(kMiddle * pow(x / kMiddle, kToe), x, straight);
    const float3 high = kGt7White * (kStraight + k) -
                        kGt7White * k * exp(kStraight / k) * exp(-x / (k * kGt7White));
    return select(x < kStraight * kGt7White, low, high);
}

float3 toneMapGt7(float3 color)
{
    // Of light past what PQ has nothing is known.
    color = clamp(bt709ToBt2020(color) * kGt7White, 0.0, 100.0);
    const float3 each = gt7Curve(color);
    const float3 before = nitsToIctcp(color * 100.0);
    const float white = nitsToIctcp((float3)(kGt7White * 100.0)).x;
    const float chroma = 1.0 - smoothstep(0.98, 1.16, before.x / white);
    const float3 kept =
        ictcpToNits(float3(nitsToIctcp(each * 100.0).x, before.yz * chroma)) / 100.0;
    const float3 seen = min(lerp(each, kept, 0.6), kGt7White) / kGt7White;
    return saturate(bt2020ToBt709(seen));
}

#endif
