#ifndef PH_SHADER_GRAPH_LAYER_HLSLI
#define PH_SHADER_GRAPH_LAYER_HLSLI

// A graph of a 2D layer: its colours are as seen on screen (signal), whatever
// the pictures hold and the canvas takes, so that it looks the same on an SDR
// canvas and an HDR one. color2d.hlsli has the conversions.

#include "color2d.hlsli"

float phGraphAspect() { return max(phLayer.x, 1e-6) / max(phLayer.y, 1e-6); }

float3 phGraphToSignal(float3 color) { return color; }
float3 phGraphFromSignal(float3 signal) { return signal; }

#include "shader_graph.hlsli"

// sprite.vert.hlsl's output: where in the picture the pixel is. A pass
// (PH_GRAPH_PASS, fullscreen.vert.hlsl) is drawn over the whole layer, and gets
// where on that it is.
struct PhGraphInput
{
    float2 texCoord : TEXCOORD0;
#ifndef PH_GRAPH_PASS
    float4 position : SV_Position;
#endif
};

// The pixel of the canvas (phGraphPoint).
static float2 phGraphPixel = (float2)0.0;

// Where on the layer the pixel is.
struct PhGraphPoint
{
    float2 uv;       // 0 to 1 across it, from the top left
    float3 position; // the same in layer heights: a circle is one here
    float2 pictureUv; // in the picture, with nothing of what is next to it
};

PhGraphPoint phGraphPoint(PhGraphInput input)
{
    PhGraphPoint at;
    // The layer may show a part of the picture, or show it mirrored.
#ifdef PH_GRAPH_PASS
    at.uv = input.texCoord;
    at.pictureUv = phInPart(phSource.xy + input.texCoord * phSource.zw);
#else
    phGraphPixel = input.position.xy;
    at.pictureUv = phInPart(input.texCoord);
    at.uv = (input.texCoord - phSource.xy) / phSource.zw;
#endif
    at.position =
        float3(at.uv.x * phGraphAspect(), at.uv.y, 0.0);
    return at;
}

float phGraphTime() { return phLayer.w; }
// Seconds since the frame before.
float phGraphFrameTime() { return phLayer.z; }

// ── Textures ─────────────────────────────────────────────────────────────────

// Straight, as every texture is but a canvas's.
float4 phGraphData(float4 sampled, int slot)
{
    if (((phTextures.z >> slot) & 1) && sampled.a > 0.0)
        sampled.rgb /= saturate(sampled.a);
    return sampled;
}

float4 phGraphColor(float4 sampled, int slot)
{
    sampled = phGraphData(sampled, slot);
    if ((phTextures.y >> slot) & 1)
        sampled.rgb = phEncode22(sampled.rgb);
    return sampled;
}

// ── The layer's picture ──────────────────────────────────────────────────────

// Where in it a point of the layer is. Past the layer's edge the edge goes on:
// what is beyond may be a part of the picture that is cropped away. Half a texel
// inside it, or a smooth sampler mixes in what is beyond, which in an image that
// repeats is its other side.
float2 phGraphPictureUv(Texture2D picture, float2 uv)
{
    float2 texels;
    picture.GetDimensions(texels.x, texels.y);
    float2 inside = min(0.5 / max(texels * abs(phSource.zw), 1.0), 0.5);
    return phSource.xy + clamp(uv, inside, 1.0 - inside) * phSource.zw;
}

// A texel of it. Of a layer without one, nothing.
float4 phGraphPicture(float4 sampled)
{
    if ((phTextures.w & 1) == 0)
        return (float4)0.0;
    sampled = phStraight(sampled);
    return float4(phTexelToSignal(sampled.rgb), sampled.a);
}

// The picture around `uv`, as far as `radius` in the layer's own size, nearer
// places counting for more: along a sunflower's spiral, which has no direction
// to show in the blur.
float4 phGraphBlur(Texture2D picture, SamplerState samples, float2 uv,
                   float radius, int count)
{
    // The golden angle, cosine and sine.
    const float2x2 next = float2x2(-0.73736888, -0.67549029,
                                   0.67549029, -0.73736888);
    float2 reach = max(radius, 0.0) / max(phLayer.xy, 1e-6);
    float2 way = float2(1.0, 0.0);
    float4 sum = (float4)0.0;
    float total = 0.0;
    for (int i = 0; i < count; ++i)
    {
        float part = (i + 0.5) / count;
        float weight = exp(-2.0 * part);
        float2 place = uv + way * sqrt(part) * reach;
        float4 texel = phGraphPicture(
            picture.SampleLevel(samples, phGraphPictureUv(picture, place), 0.0));
        // What is see-through has no colour to give.
        sum += float4(texel.rgb * texel.a, texel.a) * weight;
        total += weight;
        way = mul(next, way);
    }
    return sum.a > 0.0 ? float4(sum.rgb / sum.a, sum.a / total) : (float4)0.0;
}

// ── What passes drew ─────────────────────────────────────────────────────────

// A pass holds its colours premultiplied, or what is see-through would show in a
// blur; the graph has them straight.
float4 phGraphStore(float4 color)
{
    float alpha = saturate(color.a);
    return float4(color.rgb * alpha, alpha);
}
float4 phGraphTake(float4 stored)
{
    return stored.a > 0.0 ? float4(stored.rgb / stored.a, stored.a)
                          : (float4)0.0;
}

float4 phGraphSample(Texture2D picture, SamplerState samples, float2 uv)
{
    return picture.Sample(samples, uv);
}

// What is read a frame later (PhShaderGraphPass::kept): within what it is
// stored in, and nothing where it is no number. By its bits: a compiler may
// take it that there are none such.
float4 phGraphKeep(float4 drawn, float most)
{
    uint4 bits = asuint(drawn) & 0x7fffffff;
    drawn = float4(bits.x > 0x7f800000 ? 0.0 : drawn.x,
                   bits.y > 0x7f800000 ? 0.0 : drawn.y,
                   bits.z > 0x7f800000 ? 0.0 : drawn.z,
                   bits.w > 0x7f800000 ? 0.0 : drawn.w);
    return clamp(drawn, -most, most);
}

// ── What passes drew in the last while ───────────────────────────────────────

#ifdef PH_GRAPH_HISTORY_ROWS

// How long ago frame `index` was, 0 being the newest (PhShaderGraphHistory).
float phGraphFrameAge(int history, int index)
{
    return phHistories[history * PH_GRAPH_HISTORY_ROWS + 1 + index / 4]
                      [index % 4];
}

float4 phGraphFrame(Texture2DArray frames, SamplerState samples, int history,
                    float2 uv, int index)
{
    float4 about = phHistories[history * PH_GRAPH_HISTORY_ROWS];
    int layers = int(about.z);
    int layer = (int(about.x) + layers - index) % layers;
    return frames.SampleLevel(samples, float3(uv, layer), 0.0);
}

// The picture as it was `seconds` ago; the frame before this one at least.
// `blend`: between two frames it is some of both, and the nearer one otherwise.
// Before the first there is nothing, or with `holds` the first.
float4 phGraphHistory(Texture2DArray frames, SamplerState samples, int history,
                      float2 uv, float seconds, bool blend, bool holds)
{
    float4 about = phHistories[history * PH_GRAPH_HISTORY_ROWS];
    int count = int(about.y);
    if (count == 0)
        return (float4)0.0;
    // Once all are there, the oldest is as old as one may ask for.
    if (!holds && count < int(about.z) &&
        seconds > phGraphFrameAge(history, count - 1) + 0.001)
        return (float4)0.0;
    // The newest of those that are as old, or the oldest there is.
    int older = 0;
    int last = count - 1;
    while (older < last)
    {
        int middle = (older + last) / 2;
        if (phGraphFrameAge(history, middle) < seconds)
            older = middle + 1;
        else
            last = middle;
    }
    int newer = max(older - 1, 0);
    float from = phGraphFrameAge(history, newer);
    float across = phGraphFrameAge(history, older) - from;
    float part = across > 0.0 ? saturate((seconds - from) / across) : 1.0;
    if (!blend)
        part = part < 0.5 ? 0.0 : 1.0;
    if (part >= 1.0)
        return phGraphFrame(frames, samples, history, uv, older);
    float4 before = phGraphFrame(frames, samples, history, uv, newer);
    if (part <= 0.0)
        return before;
    return lerp(before, phGraphFrame(frames, samples, history, uv, older),
                part);
}

#endif

// How far along the layer a place is in the direction `angle`: 0 at the edge or
// corner it comes from, 1 at the one it goes to.
float phGraphAlong(float2 uv, float angle)
{
    float2 way = float2(cos(radians(angle)), -sin(radians(angle)));
    float2 size = max(phLayer.xy, 1e-6);
    return dot((uv - 0.5) * size, way) / dot(size, abs(way)) + 0.5;
}

// How far from `center` it is: 0 there, 1 at the corner that is the furthest.
float phGraphOutwards(float2 uv, float2 center)
{
    float2 size = max(phLayer.xy, 1e-6);
    float2 corner = max(abs(center), abs(1.0 - center)) * size;
    return length((uv - center) * size) / max(length(corner), 1e-6);
}

// The place on the line through `center`, across the direction `angle`, that is
// beside this one.
float2 phGraphOnLine(float2 uv, float2 center, float angle)
{
    float2 way = float2(cos(radians(angle)), -sin(radians(angle)));
    float2 size = max(phLayer.xy, 1e-6);
    return uv - way * dot((uv - center) * size, way) / size;
}

// ── Pictures for code written by hand ────────────────────────────────────────

static const int kPhPictureOfLayer = 0; // the one the layer shows
static const int kPhPictureOfColor = 1; // what a pass drew
static const int kPhPictureOfData = 2;  // the same, four numbers as they are

// What an argument of a Shader Code node is.
struct Picture
{
    Texture2D texels;
    SamplerState samples;
    int kind;

    // Colour as seen on screen, and alpha; or the four numbers of one of Data.
    float4 Sample(float2 uv)
    {
        return Taken(texels.Sample(samples, Place(uv)));
    }
    float4 SampleLevel(float2 uv, float level)
    {
        return Taken(texels.SampleLevel(samples, Place(uv), level));
    }
    // Of one pixel, from the top left, mixed with no other. Past the edge, the
    // one at the edge.
    float4 Load(int2 pixel)
    {
        float2 size = Size();
        return SampleLevel((clamp((float2)pixel, 0.0, size - 1.0) + 0.5) / size,
                           0.0);
    }
    // In pixels: of what the layer shows of it.
    float2 Size()
    {
        float2 size;
        texels.GetDimensions(size.x, size.y);
        if (kind == kPhPictureOfLayer)
            size = max(round(size * abs(phSource.zw)), 1.0);
        return size;
    }

    float2 Place(float2 uv)
    {
        return kind == kPhPictureOfLayer ? phGraphPictureUv(texels, uv) : uv;
    }
    float4 Taken(float4 sampled)
    {
        if (kind == kPhPictureOfLayer)
            return phGraphPicture(sampled);
        return kind == kPhPictureOfColor ? phGraphTake(sampled) : sampled;
    }
};

// One way of a Gaussian blur, across or down: `radius`, in the layer's own size,
// is two standard deviations, as phGraphBlur's is. What is wide is read from a
// smaller level of the picture, in steps that much wider, so that any radius
// takes about as many reads. Works on what is stored, and gives that.
float4 phGraphGaussian(Texture2D picture, SamplerState samples, float2 uv,
                       float radius, float2 way)
{
    float2 texels;
    picture.GetDimensions(texels.x, texels.y);
    float deviation = dot(0.5 * max(radius, 0.0) / max(phLayer.xy, 1e-6),
                          way * texels);
    // A texel of the level is half a deviation, but no finer than the pixels
    // that are drawn.
    float pixel = max(dot(abs(ddx(uv)) + abs(ddy(uv)), way * texels), 1.0);
    float level = log2(max(deviation * 0.5, pixel));
    // ⚠️ Between two levels, the finer one's texels: in steps wider than those
    // some of them count for more than others, which shows as stripes.
    float stride = exp2(floor(level));
    // What the level is blurred already, by being smaller and smooth.
    float texel = exp2(level);
    float variance = deviation * deviation - (texel * texel - 1.0) * 0.25;
    deviation = sqrt(max(variance, 1e-6));

    int count = (int)min(ceil(3.0 * deviation / stride), 12.0);
    float falls = -0.5 * pow(stride / deviation, 2.0);
    float2 next = way * stride / texels;
    float4 sum = picture.SampleLevel(samples, uv, level);
    float total = 1.0;
    for (int i = 1; i <= count; ++i)
    {
        float weight = exp(falls * i * i);
        sum += (picture.SampleLevel(samples, uv + next * i, level) +
                picture.SampleLevel(samples, uv - next * i, level)) * weight;
        total += 2.0 * weight;
    }
    return sum / total;
}

// ── Bending and finding edges ────────────────────────────────────────────────

// Where to read for what is there to come from `way` of `amount`, in the layer's
// own size, to the left and below.
float2 phGraphDisplace(float2 uv, float2 way, float amount)
{
    return uv - way * float2(amount, -amount) / max(phLayer.xy, 1e-6);
}

// What is see-through is as dark as nothing at all, and an edge all the same.
float4 phGraphPresence(Picture picture, float2 uv)
{
    float4 texel = picture.SampleLevel(uv, 0.0);
    if (picture.kind != kPhPictureOfData)
        texel.rgb *= texel.a;
    return texel;
}

// Sobel's: how steep the picture is, across and down, in whichever of its
// numbers is the steepest. 1 where one goes from 0 to 1 at once.
float phGraphEdge(Picture picture, float2 uv, float reach)
{
    float2 next = max(reach, 0.0) / max(phLayer.xy, 1e-6);
    float4 at[9];
    for (int i = 0; i < 9; ++i)
        at[i] = phGraphPresence(
            picture, uv + next * float2(i % 3 - 1, i / 3 - 1));
    float4 across = at[2] + 2.0 * at[5] + at[8] - at[0] - 2.0 * at[3] - at[6];
    float4 down = at[6] + 2.0 * at[7] + at[8] - at[0] - 2.0 * at[1] - at[2];
    float4 steep = sqrt(across * across + down * down) * 0.25;
    return max(max(steep.x, steep.y), max(steep.z, steep.w));
}

// ── Effects ──────────────────────────────────────────────────────────────────

// The sum of colours each as much as it is there, back as a colour.
float3 phGraphMean(float4 sum, float3 otherwise)
{
    return sum.a > 0.0 ? sum.rgb / sum.a : otherwise;
}

// As far off what is around it as it is already, and as much further.
float4 phGraphSharpen(Picture picture, float2 uv, float radius, float amount)
{
    const float4 here = picture.SampleLevel(uv, 0.0);
    const float2 next = max(radius, 0.0) / max(phLayer.xy, 1e-6);
    float4 sum = (float4)0.0;
    for (int i = 0; i < 9; ++i)
    {
        const int2 at = int2(i % 3 - 1, i / 3 - 1);
        const float weight = (2.0 - abs(at.x)) * (2.0 - abs(at.y));
        const float4 texel = picture.SampleLevel(uv + next * at, 0.0);
        sum += float4(texel.rgb * texel.a, texel.a) * weight;
    }
    const float3 around = phGraphMean(sum, here.rgb);
    return float4(max(here.rgb + (here.rgb - around) * amount, 0.0), here.a);
}

// The mean of what is near and alike: what is flat gets flatter, and an edge
// stays one.
float4 phGraphBilateral(Picture picture, float2 uv, float radius,
                        float tolerance, int count)
{
    const float2x2 next = float2x2(-0.73736888, -0.67549029,
                                   0.67549029, -0.73736888);
    const float2 reach = max(radius, 0.0) / max(phLayer.xy, 1e-6);
    const float4 here = picture.SampleLevel(uv, 0.0);
    const float falls = -0.5 / max(tolerance * tolerance, 1e-8);
    float2 way = float2(1.0, 0.0);
    float4 sum = float4(here.rgb * here.a, here.a);
    for (int i = 0; i < count; ++i)
    {
        const float part = (i + 0.5) / count;
        const float4 texel =
            picture.SampleLevel(uv + way * sqrt(part) * reach, 0.0);
        const float3 off = texel.rgb - here.rgb;
        const float weight = exp(-2.0 * part + dot(off, off) * falls);
        sum += float4(texel.rgb * texel.a, texel.a) * weight;
        way = mul(next, way);
    }
    return float4(phGraphMean(sum, here.rgb), here.a);
}

// Of the four squares a pixel is a corner of, the mean of the one that is most
// alike in itself: dabs of a brush, that end where things do.
float4 phGraphKuwahara(Picture picture, float2 uv, float radius)
{
    const int kSteps = 5;
    const float2 next =
        max(radius, 0.0) / (kSteps - 1) / max(phLayer.xy, 1e-6);
    const float4 here = picture.SampleLevel(uv, 0.0);
    float3 best = here.rgb;
    float least = 1e30;
    for (int corner = 0; corner < 4; ++corner)
    {
        const float2 way = float2(corner % 2 * 2 - 1, corner / 2 * 2 - 1);
        float4 sum = (float4)0.0;
        float3 squares = (float3)0.0;
        for (int i = 0; i < kSteps * kSteps; ++i)
        {
            const float4 texel = picture.SampleLevel(
                uv + way * float2(i % kSteps, i / kSteps) * next, 0.0);
            sum += float4(texel.rgb * texel.a, texel.a);
            squares += texel.rgb * texel.rgb * texel.a;
        }
        if (sum.a <= 0.0)
            continue;
        const float3 mean = sum.rgb / sum.a;
        const float3 spread = max(squares / sum.a - mean * mean, 0.0);
        const float unlike = spread.r + spread.g + spread.b;
        if (unlike < least)
        {
            least = unlike;
            best = mean;
        }
    }
    return float4(best, here.a);
}

// Red to one side and blue to the other, green where it was.
float4 phGraphShiftColors(Picture picture, float2 uv, float2 way)
{
    const float2 off = way * float2(1.0, -1.0) / max(phLayer.xy, 1e-6);
    const float4 red = picture.SampleLevel(uv - off, 0.0);
    const float4 green = picture.SampleLevel(uv, 0.0);
    const float4 blue = picture.SampleLevel(uv + off, 0.0);
    const float alpha = max(green.a, max(red.a, blue.a));
    const float3 color =
        float3(red.r * red.a, green.g * green.a, blue.b * blue.a);
    return alpha > 0.0 ? float4(color / alpha, alpha) : (float4)0.0;
}

// How much of a dot of ink there is at `place`, in cells, for a cell that is
// to be so dark.
float phGraphDot(float2 place, float ink, float pixel)
{
    // Its area is the ink, until the dots meet; from there they fill the
    // corners between them.
    ink = saturate(ink);
    const float meet = kPhGraphTurn / 8.0;
    const float reach = ink < meet
                            ? sqrt(ink * 2.0 / kPhGraphTurn)
                            : lerp(0.5, 0.7072, (ink - meet) / (1.0 - meet));
    const float from = length(place - 0.5);
    return saturate((reach - from) / max(pixel, 1e-4) + 0.5) *
           saturate(ink * 64.0);
}

// Printed: dots in rows, larger where it is darker. In colour there is a screen
// for each ink, turned so that they do not fall on one another.
float4 phGraphHalftone(Picture picture, float2 uv, float size, float angle,
                       bool colored)
{
    size = max(size, 1.0);
    const float4 here = picture.SampleLevel(uv, 0.0);
    const float3 turns = colored ? float3(15.0, 75.0, 0.0) : (float3)0.0;
    float3 paper = (float3)1.0;
    for (int ink = 0; ink < (colored ? 3 : 1); ++ink)
    {
        const float turn = radians(angle + turns[ink]);
        const float2 along = float2(cos(turn), sin(turn));
        const float2x2 to = float2x2(along.x, -along.y, along.y, along.x);
        const float2 cell = mul(to, uv * phLayer.xy) / size;
        const float2 middle = mul(floor(cell) + 0.5, to) * size;
        const float4 texel =
            picture.SampleLevel(middle / max(phLayer.xy, 1e-6), 0.0);
        const float light = colored ? texel[ink] : phGraphLuma(texel.rgb);
        const float dab =
            phGraphDot(cell - floor(cell), 1.0 - light, 1.0 / size);
        if (colored)
            paper[ink] -= dab;
        else
            paper -= dab;
    }
    return float4(paper, here.a);
}

// A tape that was played too often: lines that slip, colours that have run,
// noise, and a band of it that wanders up.
float4 phGraphVhs(Picture picture, float2 uv, float amount, float time)
{
    amount = max(amount, 0.0);
    // A tape has two hundred and forty lines, thirty times a second.
    const float lines = 240.0;
    const int row = (int)floor(uv.y * lines);
    const int frame = (int)floor(phGraphFraction(time / 100.0) * 3000.0);
    const float slip = phGraphHash(int3(row, frame, 1)) - 0.5;
    const float sway = phGraphValueNoise(float3(uv.y * 6.0, time * 1.7, 0.0)) -
                       0.5;
    // Where the band is, and how much of it a line has.
    const float place = phGraphFraction(uv.y + time * 0.11);
    const float band = smoothstep(0.90, 0.97, place) *
                       (1.0 - smoothstep(0.97, 1.0, place));
    float2 at = uv;
    at.x += (slip * 0.003 + sway * 0.006 + band * slip * 0.12) * amount;

    const float4 here = picture.SampleLevel(at, 0.0);
    // Brightness is sharp, colour is not, and comes late.
    float3 run = (float3)0.0;
    for (int i = 0; i < 8; ++i)
        run += picture.SampleLevel(
            at - float2(0.0025 * i * amount, 0.0), 0.0).rgb;
    run /= 8.0;
    float3 color = lerp(here.rgb,
                        run - phGraphLuma(run) + phGraphLuma(here.rgb),
                        saturate(amount));
    const int column = (int)floor(uv.x * 320.0);
    const float snow = phGraphHash(int3(column, row, frame + 7)) - 0.5;
    color += snow * (0.10 + band * 0.7) * amount;
    color *= 1.0 - 0.10 * saturate(amount) *
                       (0.5 - 0.5 * cos(uv.y * lines * kPhGraphTurn));
    return float4(max(color, 0.0), here.a);
}

// A tube: lines with dark between them, thicker where it is brighter, stripes
// of red, green and blue, and glass that bulges. As bright as the picture is.
float4 phGraphCrt(Picture picture, float2 uv, float lines, float curve,
                  float amount)
{
    lines = max(lines, 1.0);
    amount = saturate(amount);
    const float2 off = uv * 2.0 - 1.0;
    const float2 bent = off * (1.0 + curve * 0.25 * off.yx * off.yx);
    const float2 at = bent * 0.5 + 0.5;
    const float4 here = picture.SampleLevel(at, 0.0);

    // The beam is as wide as it is strong; what the lines around give adds up
    // to what is there.
    const float row = at.y * lines;
    float3 lit = (float3)0.0;
    for (int i = -1; i <= 1; ++i)
    {
        const float middle = floor(row) + i + 0.5;
        const float3 beam =
            picture.SampleLevel(float2(at.x, middle / lines), 0.0).rgb;
        const float3 wide = lerp(0.2, 0.42, saturate(beam));
        const float3 far = (row - middle) / wide;
        lit += beam * exp(-0.5 * far * far) / (wide * 2.5066283);
    }
    // Lines finer than the layer has pixels for would only flicker.
    const float room = phLayer.y / lines;
    lit = lerp(here.rgb, lit, amount * smoothstep(1.5, 3.0, room));

    const int stripe = (int)floor(uv.x * phLayer.x) % 3;
    const float3 mask = stripe == 0   ? float3(1.0, 0.0, 0.0)
                        : stripe == 1 ? float3(0.0, 1.0, 0.0)
                                      : float3(0.0, 0.0, 1.0);
    lit *= 1.0 + amount * 0.35 * (mask * 1.5 - 0.5);
    lit *= 1.0 - amount * 0.25 * saturate(dot(off, off) * 0.5);

    // Beyond the glass there is nothing.
    const float2 edge = (1.0 - abs(bent)) * 0.5 * phLayer.xy;
    return float4(lit, here.a * saturate(min(edge.x, edge.y) + 0.5));
}

static const int kPhGraphLongestRun = 256;

// The pixels of a row, or of a column, put in order from dark to bright: from
// one that is darker than `threshold` to the next, and no more at a time than
// `most`. Each stays in its run, so all of the picture is still there. In the
// layer's own pixels.
float4 phGraphPixelSort(Picture picture, float2 uv, float threshold, float most,
                        bool down, bool reversed)
{
    const int2 size = (int2)max(round(phLayer.xy), 1.0);
    const int2 here = clamp((int2)floor(uv * size), 0, size - 1);
    const int2 way = down ? int2(0, 1) : int2(1, 0);
    const int along = down ? here.y : here.x;
    const int row = down ? here.x : here.y;
    const int count = down ? size.y : size.x;
    const int run = clamp((int)round(most), 1, kPhGraphLongestRun);
    const float4 own = picture.SampleLevel((here + 0.5) / (float2)size, 0.0);
    if (run < 2 || phGraphLuma(own.rgb) * own.a < threshold)
        return own;

    // Where a run ends that has no dark place to end at: elsewhere in each row,
    // or there would be a line down the picture.
    const int shift = (int)(phGraphHash(int3(row, 11, 5)) * run) % run;
    const int block = (along + shift) / run * run - shift;
    const int first = max(block, 0) - along;
    const int last = min(block + run, count) - 1 - along;

    const int kBins = 64;
    int bins[64];
    int b;
    for (b = 0; b < kBins; ++b)
        bins[b] = 0;
    int from = 0;
    int to = 0;
    int i;
    // Both ways from here, as far as it is bright.
    [loop] for (i = 0; i >= first; --i)
    {
        const float4 texel = picture.SampleLevel(
            (here + way * i + 0.5) / (float2)size, 0.0);
        const float light = phGraphLuma(texel.rgb) * texel.a;
        if (light < threshold)
            break;
        from = i;
        ++bins[clamp((int)(light * kBins), 0, kBins - 1)];
    }
    [loop] for (i = 1; i <= last; ++i)
    {
        const float4 texel = picture.SampleLevel(
            (here + way * i + 0.5) / (float2)size, 0.0);
        const float light = phGraphLuma(texel.rgb) * texel.a;
        if (light < threshold)
            break;
        to = i;
        ++bins[clamp((int)(light * kBins), 0, kBins - 1)];
    }
    // The one that has as many before it as this place has; of equal ones, the
    // one that came first.
    int rank = reversed ? to : -from;
    int bin = 0;
    [loop] for (; bin < kBins - 1 && rank >= bins[bin]; ++bin)
        rank -= bins[bin];
    [loop] for (i = from; i <= to; ++i)
    {
        const float4 texel = picture.SampleLevel(
            (here + way * i + 0.5) / (float2)size, 0.0);
        const float light = phGraphLuma(texel.rgb) * texel.a;
        if (clamp((int)(light * kBins), 0, kBins - 1) != bin)
            continue;
        if (rank == 0)
            return texel;
        --rank;
    }
    return own;
}

// Which way a stroke goes at a place, one long: along the contours of the
// picture, or with a noise. `before` where the picture says nothing, and never
// back against it.
float2 phGraphStroke(Picture picture, float2 uv, float size, bool contours,
                     float time, float2 before)
{
    float2 way;
    if (contours)
    {
        const float2 next = max(size * 0.25, 1.0) / max(phLayer.xy, 1e-6);
        const float2 rise = float2(
            phGraphLuma(picture.SampleLevel(uv + next * float2(1, 0), 0.0).rgb) -
                phGraphLuma(
                    picture.SampleLevel(uv - next * float2(1, 0), 0.0).rgb),
            phGraphLuma(picture.SampleLevel(uv + next * float2(0, 1), 0.0).rgb) -
                phGraphLuma(
                    picture.SampleLevel(uv - next * float2(0, 1), 0.0).rgb));
        const float steep = length(rise);
        if (steep < 0.004)
            return before;
        way = float2(-rise.y, rise.x) / steep;
    }
    else
    {
        const float turn =
            phGraphNoise(float3(uv * phLayer.xy / max(size, 1.0), time), 2) *
            kPhGraphTurn * 2.0;
        way = float2(cos(turn), sin(turn));
    }
    return dot(way, before) < 0.0 ? -way : way;
}

// Each pixel mixed with those along the stroke it is on: a picture painted with
// a brush, or one that flows.
float4 phGraphFlow(Picture picture, float2 uv, float reach, float size,
                   bool contours, float time)
{
    const int kSteps = 10;
    const float2 next = max(reach, 0.0) * 0.5 / kSteps / max(phLayer.xy, 1e-6);
    const float4 here = picture.SampleLevel(uv, 0.0);
    // Level, where there is nothing to go by at all.
    const float2 begin = phGraphStroke(picture, uv, size, contours, time,
                                       float2(1.0, 0.0));
    float4 sum = float4(here.rgb * here.a, here.a);
    float total = 1.0;
    for (int side = 0; side < 2; ++side)
    {
        float2 way = side == 0 ? begin : -begin;
        float2 at = uv;
        for (int i = 1; i <= kSteps; ++i)
        {
            at += way * next;
            const float4 texel = picture.SampleLevel(at, 0.0);
            const float weight = 1.0 - (float)i / (kSteps + 1);
            sum += float4(texel.rgb * texel.a, texel.a) * weight;
            total += weight;
            way = phGraphStroke(picture, at, size, contours, time, way);
        }
    }
    return float4(phGraphMean(sum, here.rgb), sum.a / total);
}

// Along a line, as a camera has it that moved.
float4 phGraphDirectionalBlur(Picture picture, float2 uv, float radius,
                              float angle)
{
    const int kReads = 32;
    const float2 way =
        float2(cos(radians(angle)), -sin(radians(angle))) * max(radius, 0.0) /
        max(phLayer.xy, 1e-6);
    float4 sum = (float4)0.0;
    float total = 0.0;
    for (int i = 0; i < kReads; ++i)
    {
        const float part = (i + 0.5) / kReads * 2.0 - 1.0;
        const float weight = exp(-2.0 * part * part);
        const float4 texel = picture.SampleLevel(uv + way * part, 0.0);
        sum += float4(texel.rgb * texel.a, texel.a) * weight;
        total += weight;
    }
    return float4(phGraphMean(sum, (float3)0.0), sum.a / total);
}

// The brightest of what is near, or below 0 the darkest, each colour by itself:
// light parts grow or shrink, and so does what is there at all.
float4 phGraphGrow(Picture picture, float2 uv, float radius)
{
    // Every pixel up to this far; beyond it they are read further apart.
    const int kMost = 6;
    const float reach = abs(radius);
    const int steps = clamp((int)ceil(reach - 0.01), 1, kMost);
    const float2 next = reach / steps / max(phLayer.xy, 1e-6);
    const float side = radius < 0.0 ? -1.0 : 1.0;
    float4 most = (float4)-1e30;
    for (int y = -steps; y <= steps; ++y)
        for (int x = -steps; x <= steps; ++x)
        {
            if (x * x + y * y > steps * steps + 1)
                continue;
            const float4 texel =
                picture.SampleLevel(uv + float2(x, y) * next, 0.0);
            most = max(most, float4(texel.rgb * texel.a, texel.a) * side);
        }
    return float4(phGraphMean(most * side, (float3)0.0), most.a * side);
}

// Of the 25 pixels around, the one in the middle once they are sorted, each
// colour by itself: specks go, and an edge stays where it is.
float4 phGraphMedian(Picture picture, float2 uv, float radius)
{
    const float2 next = max(radius, 0.0) / 2.0 / max(phLayer.xy, 1e-6);
    // Of one that starts with nothing in it Metal's compiler (macOS 27.3) leaves
    // out what is written to it.
    float4 near[25] = (float4[25])0;
    int i;
    for (i = 0; i < 25; ++i)
        near[i] = picture.SampleLevel(
            uv + float2(i % 5 - 2, i / 5 - 2) * next, 0.0);
    float4 median = near[12];
    for (i = 0; i < 25; ++i)
    {
        float4 below = (float4)0.0;
        float4 upTo = (float4)0.0;
        for (int k = 0; k < 25; ++k)
        {
            below += 1.0 - step(near[i], near[k]);
            upTo += step(near[k], near[i]);
        }
        // As many are less as may be, and with those like it more than half.
        const float4 isIt = step(below, 12.0) * step(13.0, upTo);
        median = lerp(median, near[i], isIt);
    }
    return median;
}

// How much of what is read there is of the picture: past its edge it goes on,
// but no light comes from there. Between the two it fades as a texel does.
float phGraphWithin(float2 uv, float level)
{
    const float2 inside = (0.5 - abs(uv - 0.5)) * phLayer.xy;
    // A level between two is a mix of both.
    const float larger = floor(level);
    const float2 one = saturate(inside * exp2(-larger) + 0.5);
    const float2 other = saturate(inside * exp2(-larger - 1.0) + 0.5);
    return lerp(one.x * one.y, other.x * other.y, level - larger);
}

// The light there beyond the threshold, all of it where it is 1.
float3 phGraphGlare(Picture picture, float2 uv, float level, float threshold)
{
    const float4 texel = picture.SampleLevel(uv, level);
    const float3 color = texel.rgb * texel.a * phGraphWithin(uv, level);
    return color * saturate((phGraphLuma(color) - threshold) /
                            max(1.0 - threshold, 0.05));
}

// Light that runs out of what is brighter than `threshold`, along `lines` lines
// that cross there, as a star filter has it.
float4 phGraphStreaks(Picture picture, float2 uv, float threshold,
                      float length, float lines, float angle, float strength)
{
    const int kReads = 32;
    const float4 here = picture.SampleLevel(uv, 0.0);
    const int count = clamp((int)round(lines), 1, 8);
    const float2 pixel = 1.0 / max(phLayer.xy, 1e-6);
    const float gap = max(length, 0.0) / kReads;
    // Between two reads nothing is missed, nor is there a step: the smaller
    // picture has a pixel for more than that.
    const float level = max(log2(max(gap, 1e-3)) + 0.5, 0.0);
    float3 light = (float3)0.0;
    float total = 0.0;
    for (int i = 0; i < kReads; ++i)
    {
        const float part = (i + 0.5) / kReads;
        const float weight = (1.0 - part) * exp(-3.0 * part);
        total += weight;
        for (int k = 0; k < count * 2; ++k)
        {
            const float turn = radians(angle) + kPhGraphTurn * 0.5 * k / count;
            const float2 from =
                uv + float2(cos(turn), -sin(turn)) * part * length * pixel;
            light += weight * phGraphGlare(picture, from, level, threshold);
        }
    }
    light *= strength / total;
    // There where the picture itself is not, too.
    const float alpha = saturate(max(here.a, phGraphLuma(light)));
    return float4((here.rgb * here.a + light) / max(alpha, 1e-6), alpha);
}

// Light that goes to and fro in a lens: pictures of what is bright on the other
// side of the middle, one further out than the other, and a ring around it.
float4 phGraphLensFlare(Picture picture, float2 uv, float threshold,
                        float ghosts, float spread, float halo, float fringe,
                        float strength)
{
    const float4 here = picture.SampleLevel(uv, 0.0);
    const float2 way = uv - 0.5;
    const int count = clamp((int)round(ghosts), 0, 8);
    float3 light = (float3)0.0;
    int c;
    for (int i = 0; i < count; ++i)
    {
        const float place = max(spread, 0.0) * (i + 1.0) / count;
        if (place < 1e-3)
            continue;
        // Fainter the larger it is: it is the same light.
        const float faint = 1.0 / (1.0 + place * place);
        for (c = 0; c < 3; ++c)
        {
            // Red bends the least.
            const float at = place * (1.0 + (1 - c) * fringe);
            light[c] += faint * phGraphGlare(picture, 0.5 - way / at,
                                             max(1.0 - log2(at), 0.0) + 1.0,
                                             threshold)[c];
        }
    }
    const float2 heights = way * float2(phGraphAspect(), 1.0);
    const float away = length(heights);
    if (halo > 0.0 && away > 1e-5)
    {
        const float2 outwards = heights / away / float2(phGraphAspect(), 1.0);
        for (c = 0; c < 3; ++c)
        {
            const float at = halo * (1.0 + (1 - c) * fringe);
            light[c] += 0.5 * phGraphGlare(picture, uv - outwards * at, 2.0,
                                           threshold)[c];
        }
    }
    light *= strength;
    const float alpha = saturate(max(here.a, phGraphLuma(light)));
    return float4((here.rgb * here.a + light) / max(alpha, 1e-6), alpha);
}

// A picture that came through in part: blocks of it that are somewhere else,
// some with their colours apart, and others again `rate` times a second.
float4 phGraphBlockGlitch(Picture picture, float2 uv, float amount, float size,
                          float rate, float time)
{
    amount = saturate(amount);
    const int frame = (int)floor(phGraphFraction(time * rate / 4096.0) * 4096.0);
    const float2 block = max(size, 1.0) / max(phLayer.xy, 1e-6);
    // Large ones and small ones, wider than they are high.
    float2 way = (float2)0.0;
    float apart = 0.0;
    for (int i = 0; i < 2; ++i)
    {
        const float scale = i == 0 ? 1.0 : 0.37;
        const int2 cell = (int2)floor(uv / (block * float2(2.5, 1.0) * scale));
        const float3 dice = phGraphHash3(int3(cell, frame * 2 + i));
        if (dice.x < amount * 0.5)
        {
            way += (dice.yz - 0.5) * block * float2(6.0, 1.5) * scale;
            apart += frac(dice.x * 97.0) * 0.5;
        }
    }
    const float2 shift = float2(apart * block.x, 0.0);
    const float4 here = picture.SampleLevel(uv + way, 0.0);
    return float4(picture.SampleLevel(uv + way + shift, 0.0).r, here.g,
                  picture.SampleLevel(uv + way - shift, 0.0).b, here.a);
}

// Out from a point, or around it: the further off, the longer, `amount` times
// as long as it is far.
float4 phGraphRadialBlur(Picture picture, float2 uv, float2 center,
                         float amount, bool around)
{
    const int kReads = 48;
    const float2 from = phGraphFrom(uv, center);
    float4 sum = (float4)0.0;
    for (int i = 0; i < kReads; ++i)
    {
        const float part = ((i + 0.5) / kReads - 0.5) * amount;
        float2 at = from * (1.0 + part);
        if (around)
        {
            const float c = cos(part);
            const float s = sin(part);
            at = float2(from.x * c - from.y * s, from.x * s + from.y * c);
        }
        const float4 texel = picture.SampleLevel(phGraphBack(at, center), 0.0);
        sum += float4(texel.rgb * texel.a, texel.a);
    }
    return float4(phGraphMean(sum, (float3)0.0), sum.a / kReads);
}

// Sharp in a band across it and blurred beyond, as something small is that is
// seen from close by.
float4 phGraphTiltShift(Picture picture, float2 uv, float place, float width,
                        float angle, float radius)
{
    const float2 off =
        (uv - float2(0.5, place)) * float2(phGraphAspect(), -1.0);
    const float2 across = float2(-sin(radians(angle)), cos(radians(angle)));
    const float beyond = abs(dot(off, across)) - max(width, 0.0) * 0.5;
    // All of it a quarter of the height further.
    const float reach = max(radius, 0.0) * smoothstep(0.0, 0.25, beyond);
    const float4 here = picture.SampleLevel(uv, 0.0);
    if (reach < 0.5)
        return here;

    const int kReads = 64;
    const float2x2 next = float2x2(-0.73736888, -0.67549029,
                                   0.67549029, -0.73736888);
    float2 way = float2(1.0, 0.0);
    float4 sum = (float4)0.0;
    for (int i = 0; i < kReads; ++i)
    {
        // A disc and no bell: a lens has it that way.
        const float2 at = uv + way * sqrt((i + 0.5) / kReads) * reach /
                                   max(phLayer.xy, 1e-6);
        const float4 texel = picture.SampleLevel(at, 0.0);
        sum += float4(texel.rgb * texel.a, texel.a);
        way = mul(next, way);
    }
    return float4(phGraphMean(sum, here.rgb), sum.a / kReads);
}

// So many levels of each colour and none between them, but for a pattern of
// dots that has as much of the one as of the other.
float4 phGraphPosterize(Picture picture, float2 uv, float levels, float dither,
                        float size)
{
    const float4 here = picture.SampleLevel(uv, 0.0);
    const float steps = max(round(levels), 2.0) - 1.0;
    const int2 cell = (int2)floor(uv * phLayer.xy / max(size, 1.0));
    // Bayer's, of four by four: each half of the last, laid between.
    const int2 a = cell & 1;
    const int2 b = (cell >> 1) & 1;
    const int order = 4 * (2 * (a.x ^ a.y) + a.y) + 2 * (b.x ^ b.y) + b.y;
    const float off = ((order + 0.5) / 16.0 - 0.5) * saturate(dither);
    return float4(saturate(floor(saturate(here.rgb) * steps + 0.5 + off) /
                           steps),
                  here.a);
}

// The picture made of itself: small ones side by side, each in the colour that
// is there in the large one.
float4 phGraphPictureMosaic(Picture picture, float2 uv, float count,
                            float tint)
{
    count = max(round(count), 1.0);
    const float2 cell = floor(uv * count);
    const float4 whole = picture.SampleLevel(uv, 0.0);
    // Smaller levels, or little of it would be read.
    const float level = max(log2(count * picture.Size().x /
                                 max(phLayer.x, 1.0)), 0.0);
    const float4 small = picture.SampleLevel(uv * count - cell, level);
    const float4 there = picture.SampleLevel(
        (cell + 0.5) / count, log2(max(picture.Size().x / count, 1.0)));
    const float3 colored = there.rgb * (0.5 + phGraphLuma(small.rgb));
    return float4(lerp(small.rgb, colored, saturate(tint)), whole.a);
}

#include "shader_graph_fluid.hlsli"

// ── What the graph comes to ──────────────────────────────────────────────────

// Tinted and faded as any layer is (sprite.frag.hlsl).
float4 phGraphLayer(float3 color, float opacity)
{
    // A picture of light on an SDR canvas is toned down, whether this shader
    // read it or a pass did.
    const bool passed = (phTextures.w & 2) != 0;
    float3 shown = passed && !phTargetLinear()
                       ? phEncode22(toneMapToSdr(phDecode22(color)))
                       : phSignalToTarget(color);
    float4 result =
        float4(shown, saturate(opacity)) * phColorToTarget(phTint);
    if (result.a < 0.001) discard;
    result = phBlendOutput(result);
    return passed || phSourceLinear() ? phLightOutput(result, phGraphPixel)
                                      : result;
}

#endif // PH_SHADER_GRAPH_LAYER_HLSLI
