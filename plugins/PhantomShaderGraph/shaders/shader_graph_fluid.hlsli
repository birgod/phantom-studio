#ifndef PH_SHADER_GRAPH_FLUID_HLSLI
#define PH_SHADER_GRAPH_FLUID_HLSLI

// A fluid that fills the layer, in passes of four numbers: x and y are how it
// moves, in layer heights a second (x to the right, y down), z its pressure.
//
// The pressure is what keeps it from piling up: what would flow into a place
// and not out again is pushed aside. It is worked out as what is wrong with the
// last frame's (phFluidError), on grids from a cell or a few for the whole layer
// up to its own. The coarse ones see to the large movements, which going from
// neighbour to neighbour alone takes hundreds of rounds for. What one frame
// leaves of the error comes back twice as large in the next: less than half of
// it may be left, at any scale and in layers of any size.

// A texel of a grid, `cell` being one of its own or just past its edge. There
// it is what it is this side of a wall, and the opposite past an open edge, so
// that it is nothing on the edge itself.
float phFluidBeyond(int2 cell, int2 size, bool walls)
{
    return walls || all(cell == clamp(cell, 0, size - 1)) ? 1.0 : -1.0;
}

// The pass that is being drawn, from where on it the pixel is.
int2 phFluidDrawn(float2 uv)
{
    return max(int2(round(1.0 / float2(ddx(uv.x), ddy(uv.y)))), 1);
}

int2 phFluidSize(Texture2D grid)
{
    uint2 size;
    grid.GetDimensions(size.x, size.y);
    return int2(size);
}

float2 phFluidVelocity(Texture2D grid, int2 cell, int2 size)
{
    return grid.Load(int3(clamp(cell, 0, size - 1), 0)).xy;
}

// ── What moves in a picture ──────────────────────────────────────────────────

// How a picture moved around `uv` from one frame to the next, in uv, looking at
// what is `reach` of the layer's height across: where in `before` it is that
// this was, given a first guess. `sure`: 0 where there is nothing to tell it by.
float2 phFluidShift(Texture2D now, SamplerState nowSamples, Texture2D before,
                    SamplerState beforeSamples, float2 uv, float reach,
                    float2 guess, out float sure)
{
    const float2 stride = reach * float2(1.0 / phGraphAspect(), 1.0);
    // As smooth as the steps are wide.
    const float level =
        max(log2(max(reach * float(phFluidSize(now).y), 1e-6)), 0.0);
    float xx = 0.0, xy = 0.0, yy = 0.0;
    float2 against = (float2)0.0;
    for (int y = -1; y <= 1; ++y)
        for (int x = -1; x <= 1; ++x) {
            const float2 at = uv + stride * float2(x, y);
            const float2 was = at - guess;
            const float2 right = float2(0.5 * stride.x, 0.0);
            const float2 down = float2(0.0, 0.5 * stride.y);
            const float4 across =
                now.SampleLevel(nowSamples, at + right, level) -
                now.SampleLevel(nowSamples, at - right, level) +
                before.SampleLevel(beforeSamples, was + right, level) -
                before.SampleLevel(beforeSamples, was - right, level);
            const float4 along =
                now.SampleLevel(nowSamples, at + down, level) -
                now.SampleLevel(nowSamples, at - down, level) +
                before.SampleLevel(beforeSamples, was + down, level) -
                before.SampleLevel(beforeSamples, was - down, level);
            const float4 change = now.SampleLevel(nowSamples, at, level) -
                                  before.SampleLevel(beforeSamples, was, level);
            xx += dot(across, across);
            xy += dot(across, along);
            yy += dot(along, along);
            against += float2(dot(across, change), dot(along, change));
        }
    // Each is twice the slope. What is as faint as a camera's noise says
    // nothing, and along an edge only the way across it is known.
    const float faint = 0.01;
    xx = 0.25 * xx + faint;
    yy = 0.25 * yy + faint;
    xy *= 0.25;
    against *= 0.5;
    const float area = xx * yy - xy * xy;
    const float2 shift =
        -float2(yy * against.x - xy * against.y,
                xx * against.y - xy * against.x) / area;
    sure = saturate((xx + yy - 2.0 * faint) / (xx + yy + 8.0 * faint));
    // Further than it can see is a guess.
    return guess + clamp(shift, -1.5, 1.5) * stride;
}

// How the picture moves, in layer heights a second, and how sure that is.
float3 phFluidMotion(Texture2D now, SamplerState nowSamples, Texture2D before,
                     SamplerState beforeSamples, float2 uv)
{
    const float seconds = phGraphFrameTime();
    // Before the first frame there was no picture, nor was all of it drawn.
    if (seconds <= 0.0)
        return (float3)0.0;
    float sure;
    float2 shift = phFluidShift(now, nowSamples, before, beforeSamples, uv,
                                1.0 / 20.0, (float2)0.0, sure);
    shift = phFluidShift(now, nowSamples, before, beforeSamples, uv,
                         1.0 / 60.0, shift, sure);
    return float3(shift * float2(phGraphAspect(), 1.0) / seconds, sure);
}

// ── A step of it ─────────────────────────────────────────────────────────────

// How it turns at a cell: clockwise is above 0.
float phFluidCurl(Texture2D fluid, int2 cell, int2 size)
{
    return 0.5 * (phFluidVelocity(fluid, cell + int2(1, 0), size).y -
                  phFluidVelocity(fluid, cell - int2(1, 0), size).y -
                  phFluidVelocity(fluid, cell + int2(0, 1), size).x +
                  phFluidVelocity(fluid, cell - int2(0, 1), size).x);
}

// It moves on, taking its movement along, and is pushed. `stir`: how what is in
// it moves (xy) and how much of that it takes on (z).
float4 phFluidStir(Texture2D before, SamplerState samples, float2 uv,
                   float3 stir, float2 push, float swirl, float halfLife,
                   bool walls)
{
    const float seconds = phGraphFrameTime();
    if (seconds <= 0.0)
        return (float4)0.0;
    const int2 size = phFluidSize(before);
    const int2 cell = int2(uv * float2(size));
    const float2 perHeight = float2(1.0 / phGraphAspect(), 1.0);
    // Where what is here now was a frame ago, by how it moved half way.
    const float4 here = before.SampleLevel(samples, uv, 0.0);
    const float2 midway =
        before.SampleLevel(samples, uv - 0.5 * seconds * here.xy * perHeight, 0.0).xy;
    const float2 from = uv - seconds * midway * perHeight;
    float2 velocity = before.SampleLevel(samples, from, 0.0).xy;
    // What comes in over an open edge was at rest: did it come in as fast as
    // what is there, it would get faster by itself.
    if (!walls) {
        const float2 outside = max(-from, from - 1.0) * float2(size);
        velocity *= 1.0 - saturate(max(outside.x, outside.y));
    }
    velocity *= exp2(-seconds / max(halfLife, 1e-6));

    // What turns is blurred away as it is carried from cell to cell: some of it
    // is given back, around where it turns the most. After a frame that took
    // long no more than after two short ones, or it would feed on itself.
    const float curl = phFluidCurl(before, cell, size);
    const float2 rise = float2(
        abs(phFluidCurl(before, cell + int2(1, 0), size)) -
            abs(phFluidCurl(before, cell - int2(1, 0), size)),
        abs(phFluidCurl(before, cell + int2(0, 1), size)) -
            abs(phFluidCurl(before, cell - int2(0, 1), size)));
    const float2 inwards = rise / (length(rise) + 1e-4);
    velocity += swirl * min(seconds * 60.0, 2.0) * 0.5 * curl *
                float2(inwards.y, -inwards.x);

    velocity += push * seconds;
    // Within a twentieth of a second it goes along with what moves in it.
    const float taken =
        saturate(stir.z) * smoothstep(0.005, 0.05, length(stir.xy));
    velocity = lerp(velocity, stir.xy, taken * (1.0 - exp2(-seconds / 0.03)));
    // No faster than across the layer in a frame or so.
    velocity *= min(1.0, 1.0 / max(length(velocity) * seconds, 1e-6));
    // The mean of the pressure means nothing: it is not to add up.
    return float4(velocity, 0.99 * here.z, 1.0);
}

// What the pressure leaves to be done: more that flows out than in, as x. y and
// z are how many of the fluid's own cells one of these is across and down.
float4 phFluidError(Texture2D stirred, float2 uv, bool walls)
{
    const int2 size = phFluidSize(stirred);
    const int2 cell = int2(uv * float2(size));
    const float4 here = stirred.Load(int3(cell, 0));
    float flow = 0.0;
    float around = 0.0;
    for (int i = 0; i < 4; ++i) {
        const int way = i < 2 ? 1 : -1;
        const bool across = (i & 1) == 0;
        const int2 next = cell + (across ? int2(way, 0) : int2(0, way));
        const float4 there = stirred.Load(int3(clamp(next, 0, size - 1), 0));
        const float beyond = phFluidBeyond(next, size, walls);
        around += beyond * there.z;
        // Nothing goes through a wall: past it, it moves the other way.
        const bool past = any(next != clamp(next, 0, size - 1));
        flow += way * (past && walls ? -1.0 : 1.0) *
                (across ? there.x : there.y);
    }
    return float4(0.5 * flow - (around - 4.0 * here.z), 1.0, 1.0, 1.0);
}

// The error on a grid as fine or coarser: the mean over what the cell covers,
// parts of cells for their part. Grids do not fit in each other by whole cells,
// and what were left out or counted twice would be a pressure from nowhere.
float phFluidErrorAt(Texture2D error, int2 cell, int2 size)
{
    const int2 from = phFluidSize(error);
    const float2 covers = float2(from) / float2(size);
    const float2 begin = float2(clamp(cell, 0, size - 1)) * covers;
    const float2 end = begin + covers;
    const int2 first = int2(floor(begin + 1e-3));
    const int2 last = min(int2(ceil(end - 1e-3)), from) - 1;
    float sum = 0.0;
    float area = 0.0;
    for (int y = first.y; y <= last.y; ++y)
        for (int x = first.x; x <= last.x; ++x) {
            const float2 part = min(end, float2(x, y) + 1.0) -
                                max(begin, float2(x, y));
            sum += part.x * part.y * error.Load(int3(x, y, 0)).x;
            area += part.x * part.y;
        }
    return sum / area;
}

// The error on a coarser grid, for grids that are coarser still to read.
float4 phFluidGather(Texture2D error, float2 uv)
{
    const int2 size = phFluidDrawn(uv);
    return float4(phFluidErrorAt(error, int2(uv * float2(size)), size),
                  error.Load(int3(0, 0, 0)).yz * float2(phFluidSize(error)) /
                      float2(size),
                  1.0);
}

static const int2 kFluidWays[4] = {int2(1, 0), int2(-1, 0), int2(0, 1),
                                   int2(0, -1)};

// How much the neighbours across (x) and down (y) count for on a grid, whose
// cells are not quite square, and what divides their sum (z). Between two walls
// a cell apart there is nobody to ask.
float3 phFluidWeights(Texture2D error, int2 size, bool walls)
{
    const float2 covers = error.Load(int3(0, 0, 0)).yz *
                          float2(phFluidSize(error)) / float2(size);
    float2 weights = 1.0 / (covers * covers);
    if (walls)
        weights *= float2(size.x > 1 ? 1.0 : 0.0, size.y > 1 ? 1.0 : 0.0);
    const float sum = 2.0 * (weights.x + weights.y);
    return float3(weights, sum > 0.0 ? 1.0 / sum : 0.0);
}

// What a coarser grid found, at a cell of this one. Towards an open edge it goes
// down to nothing.
float phFluidGuess(Texture2D coarser, SamplerState samples, int2 cell,
                   int2 size, bool walls)
{
    const float2 uv = (float2(clamp(cell, 0, size - 1)) + 0.5) / float2(size);
    float found = coarser.SampleLevel(samples, uv, 0.0).x;
    if (!walls) {
        const float2 inside =
            min(2.0 * min(uv, 1.0 - uv) * float2(phFluidSize(coarser)), 1.0);
        found *= inside.x * inside.y;
    }
    return phFluidBeyond(cell, size, walls) * found;
}

// How far a round goes towards what the neighbours say, in the first and the
// second: one too far and one not far enough, which together leave little of
// whatever is a few cells across.
static const float2 kFluidPace = float2(1.8, 0.56);

// Two rounds on the coarsest grid, where there is nothing to go on from.
float4 phFluidBegin(Texture2D error, float2 uv, bool walls)
{
    const int2 size = phFluidDrawn(uv);
    const int2 cell = int2(uv * float2(size));
    const float3 weights = phFluidWeights(error, size, walls);
    const float mine = phFluidErrorAt(error, cell, size);
    float around = 0.0;
    for (int i = 0; i < 4; ++i) {
        const int2 next = cell + kFluidWays[i];
        around -= (i < 2 ? weights.x : weights.y) * kFluidPace.x * weights.z *
                  phFluidBeyond(next, size, walls) *
                  phFluidErrorAt(error, next, size);
    }
    return float4(lerp(-kFluidPace.x * weights.z * mine,
                       weights.z * (around - mine), kFluidPace.y),
                  0.0, 0.0, 1.0);
}

// Two rounds, going on from what a coarser grid found.
float4 phFluidRelax(Texture2D error, Texture2D coarser, SamplerState samples,
                    float2 uv, bool walls)
{
    const int2 size = phFluidDrawn(uv);
    const int2 cell = int2(uv * float2(size));
    const float3 weights = phFluidWeights(error, size, walls);
    float mine = 0.0;
    float own = 0.0;
    float around = 0.0;
    for (int i = -1; i < 4; ++i) {
        const int2 wanted = i < 0 ? cell : cell + kFluidWays[max(i, 0)];
        const int2 at = clamp(wanted, 0, size - 1);
        const float wrong = phFluidErrorAt(error, at, size);
        float sum = -wrong;
        for (int j = 0; j < 4; ++j)
            sum += (j < 2 ? weights.x : weights.y) *
                   phFluidGuess(coarser, samples, at + kFluidWays[j], size,
                                walls);
        const float next = lerp(phFluidGuess(coarser, samples, at, size, walls),
                                weights.z * sum, kFluidPace.x);
        if (i < 0) {
            mine = wrong;
            own = next;
        } else {
            around += (i < 2 ? weights.x : weights.y) *
                      phFluidBeyond(wanted, size, walls) * next;
        }
    }
    return float4(lerp(own, weights.z * (around - mine), kFluidPace.y), 0.0, 0.0,
                  1.0);
}

// As it is stirred, less what the pressure pushes back.
float4 phFluidSettle(Texture2D stirred, Texture2D found, float2 uv, bool walls)
{
    const int2 size = phFluidSize(stirred);
    const int2 cell = int2(uv * float2(size));
    float around[4];
    for (int i = 0; i < 4; ++i) {
        const int2 next = cell + kFluidWays[i];
        const int3 at = int3(clamp(next, 0, size - 1), 0);
        around[i] = phFluidBeyond(next, size, walls) *
                    (stirred.Load(at).z + found.Load(at).x);
    }
    const float4 here = stirred.Load(int3(cell, 0));
    return float4(here.xy - 0.5 * float2(around[0] - around[1],
                                         around[2] - around[3]),
                  here.z + found.Load(int3(cell, 0)).x, 1.0);
}

// ── What it carries ──────────────────────────────────────────────────────────

// A picture between its pixels, by a curve through the 16 around, and no
// brighter or darker than the four next to it: read again and again it stays
// sharp, where a straight line between them blurs it a little each time. All four
// numbers go as far along the curve, or a colour would drift from its alpha.
float4 phFluidSharp(Texture2D picture, SamplerState samples, float2 uv)
{
    const int2 size = phFluidSize(picture);
    const float2 place = uv * float2(size) - 0.5;
    const float2 first = floor(place);
    const float2 f = place - first;
    const float2 weights[4] = {f * (-0.5 + f * (1.0 - 0.5 * f)),
                               1.0 + f * f * (-2.5 + 1.5 * f),
                               f * (0.5 + f * (2.0 - 1.5 * f)),
                               f * f * (-0.5 + 0.5 * f)};
    float4 curve = (float4)0.0;
    float4 straight = (float4)0.0;
    float4 least = (float4)1e9;
    float4 most = (float4)-1e9;
    for (int y = 0; y < 4; ++y)
        for (int x = 0; x < 4; ++x) {
            const int2 cell = int2(first) + int2(x - 1, y - 1);
            const float4 texel =
                picture.Load(int3(clamp(cell, 0, size - 1), 0));
            curve += weights[x].x * weights[y].y * texel;
            if (x > 0 && x < 3 && y > 0 && y < 3) {
                least = min(least, texel);
                most = max(most, texel);
                straight += (x == 1 ? 1.0 - f.x : f.x) *
                            (y == 1 ? 1.0 - f.y : f.y) * texel;
            }
        }
    const float4 bend = curve - straight;
    const float4 room =
        max(select(bend > 0.0, most - straight, straight - least), 0.0);
    const float4 far = room / max(abs(bend), 1e-9);
    return straight +
           saturate(min(min(far.x, far.y), min(far.z, far.w))) * bend;
}

// A picture that goes along with a flow. What was there a frame ago is carried
// on, fading; `now` takes its place, within `renew` seconds by half, where it is
// not see-through.
float4 phFluidCarry(Texture2D before, SamplerState beforeSamples, float4 now,
                    Texture2D flow, SamplerState flowSamples, float2 uv,
                    float flows, float halfLife, float renew)
{
    const float seconds = phGraphFrameTime();
    if (seconds <= 0.0)
        return now;
    const float2 perHeight = flows * float2(1.0 / phGraphAspect(), 1.0);
    const float2 midway =
        uv - 0.5 * seconds * perHeight *
                 flow.SampleLevel(flowSamples, uv, 0.0).xy;
    const float2 from = uv - seconds * perHeight *
                                 flow.SampleLevel(flowSamples, midway, 0.0).xy;
    const float4 carried = phFluidSharp(before, beforeSamples, from) *
                           exp2(-seconds / max(halfLife, 1e-6));
    const float taken = 1.0 - exp2(-seconds / max(renew, 1e-6));
    // Its colours have their alpha in them already: over what is there.
    return lerp(carried, now + (1.0 - now.a) * carried, taken);
}

// What a video looks like that lost its whole pictures and kept what moves:
// the last one, pushed about block by block. `amount`: how many of the blocks,
// each of them renewed within `renew` seconds by half.
float4 phFluidMosh(Texture2D before, float4 now, Texture2D moved, float2 uv,
                   float amount, float strength, float renew, float time)
{
    const float seconds = phGraphFrameTime();
    if (seconds <= 0.0)
        return now;
    const int2 block = int2(uv * float2(phFluidSize(moved)));
    const int moment = int(phGraphFraction(time / 4096.0) * 4096000.0);
    const float3 dice = phGraphHash3(int3(block, moment));
    if (phGraphHash(int3(block, -7)) >= amount ||
        dice.x < 1.0 - exp2(-seconds / max(renew, 1e-6)))
        return now;
    // By whole pixels, or it would blur. What is less than one is one now and
    // then.
    const int2 size = phFluidSize(before);
    const float3 way = moved.Load(int3(block, 0)).xyz;
    const int2 shift = int2(floor(
        way.xy * way.z * strength * seconds * float(size.y) + dice.yz));
    return before.Load(
        int3(clamp(int2(uv * float2(size)) - shift, 0, size - 1), 0));
}

#endif
