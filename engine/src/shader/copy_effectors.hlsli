// What the effectors about them do to the copies of a mesh
// (PhMeshCopies::Effector). The one that includes this has particle_hash,
// gradient_noise and points.hlsli before it, and declares the pictures and
// `effectors`, 160 bytes each: from the world to the effector's own frame, where a metre is a metre,
// three rows; half its size and its kind; its area, falloff, whether it works
// outside, and its strength; how far it moves them and how much of its colour
// they take; how it turns them, in radians, and its seed; how it sizes them and
// whether its waves are rings; its colour, as light; and how large the noise or
// a wave is and how far it has gone on. Of a sound the size is followed by how
// its bands lie, which number its first is of those after the effectors, and how
// many there are; of a picture there are how wide and high it is, which one, and
// 1 where it holds linear light plus 2 where its colour is scaled by its alpha.

#include "area_share.hlsli"

// About Z, then X, then Y, as PhQuaternion::fromEulerYXZ.
float4 turnOf(float3 angles)
{
    float3 s, c;
    sincos(angles * 0.5, s, c);
    return turnAfter(float4(0, s.y, 0, c.y),
                     turnAfter(float4(s.x, 0, 0, c.x), float4(0, 0, s.z, c.z)));
}

// The turn a matrix without a size makes.
float4 turnOf(float3x3 m)
{
    // From the largest of the four, so that none is divided by nearly nothing.
    const float4 four = float4(m[0][0] - m[1][1] - m[2][2], m[1][1] - m[0][0] - m[2][2],
                               m[2][2] - m[0][0] - m[1][1], m[0][0] + m[1][1] + m[2][2]);
    float4 q;
    if (four.w >= max(four.x, max(four.y, four.z)))
        q = float4(m[2][1] - m[1][2], m[0][2] - m[2][0], m[1][0] - m[0][1], 1.0 + four.w);
    else if (four.x >= max(four.y, four.z))
        q = float4(1.0 + four.x, m[0][1] + m[1][0], m[0][2] + m[2][0], m[2][1] - m[1][2]);
    else if (four.y >= four.z)
        q = float4(m[0][1] + m[1][0], 1.0 + four.y, m[1][2] + m[2][1], m[0][2] - m[2][0]);
    else
        q = float4(m[0][2] + m[2][0], m[1][2] + m[2][1], 1.0 + four.z, m[1][0] - m[0][1]);
    return normalize(q);
}

// As much of a turn as `share` says, the short way round.
float4 partOf(float4 q, float share)
{
    q = q.w < 0.0 ? -q : q;
    const float s = length(q.xyz);
    if (s < 1e-7)
        return float4(0, 0, 0, 1);
    const float angle = atan2(s, q.w) * share;
    return float4(q.xyz * (sin(angle) / s), cos(angle));
}

// A copy: which way its own axes go, each of length one, how long they are, and
// where it is, in the world.
struct Placed
{
    float3 axes[3];
    float3 size;
    float3 position;
    float4 color;
};

Placed placedOf(float4x4 m, float4 color)
{
    Placed copy;
    [unroll] for (int i = 0; i < 3; ++i) {
        const float3 axis = float3(m[0][i], m[1][i], m[2][i]);
        copy.size[i] = length(axis);
        copy.axes[i] = copy.size[i] > 1e-20 ? axis / copy.size[i] : float3(0, 0, 0);
    }
    copy.position = float3(m[0][3], m[1][3], m[2][3]);
    copy.color = color;
    return copy;
}

float4x4 matrixOf(Placed copy)
{
    const float3 x = copy.axes[0] * copy.size.x, y = copy.axes[1] * copy.size.y,
                 z = copy.axes[2] * copy.size.z;
    return float4x4(float4(x.x, y.x, z.x, copy.position.x), float4(x.y, y.y, z.y, copy.position.y),
                    float4(x.z, y.z, z.z, copy.position.z), float4(0, 0, 0, 1));
}

// How much of what an effector does each copy gets, and which way: -1 to 1, of
// its colour 0 to 1. One number for all of a copy's size: it keeps its shape.
struct Drive
{
    float3 move;
    float3 turn;
    float grow;
    float tint;
};

// How loud a sound is `part` of the way from its first band to its last, and
// nothing beyond them. `first`: in bytes.
float levelAt(uint first, uint many, float part)
{
    if (many == 0 || !(part >= 0.0 && part <= 1.0))
        return 0.0;
    const float at = part * (float)(many - 1);
    const uint low = min((uint)at, many - 1), high = min(low + 1, many - 1);
    return lerp(asfloat(effectors.Load(first + low * 4)),
                asfloat(effectors.Load(first + high * 4)), at - (float)low);
}

#define PH_LOOK_AT(which)                                                                          \
    {                                                                                              \
        picture##which.GetDimensions(size.x, size.y);                                              \
        const float2 rim = 0.5 / max(size, 1.0);                                                   \
        return picture##which.SampleLevel(pictureSampler##which, clamp(uv, rim, 1.0 - rim), 0);    \
    }
// Up to the middle of its outermost pixels: one that repeats has the other
// side's past them. Nothing where there is no such picture.
float4 lookAt(uint which, float2 uv)
{
    float2 size;
    if (which == 0)
        PH_LOOK_AT(0)
    if (which == 1)
        PH_LOOK_AT(1)
    if (which == 2)
        PH_LOOK_AT(2)
    if (which == 3)
        PH_LOOK_AT(3)
    return 0.0;
}

// All of them, one after the other, on the `number`th copy. False when it is
// not shown any more.
bool affect(inout Placed copy, uint number, uint count)
{
    for (uint i = 0; i < count; ++i) {
        const uint at = i * 160;
        const float3x4 toFrame = float3x4(asfloat(effectors.Load4(at)),
                                          asfloat(effectors.Load4(at + 16)),
                                          asfloat(effectors.Load4(at + 32)));
        const float4 sizeKind = asfloat(effectors.Load4(at + 48));
        const float4 how = asfloat(effectors.Load4(at + 64));
        const uint kind = (uint)sizeKind.w;
        const uint area = (uint)how.x;
        const float3 p = mul(toFrame, float4(copy.position, 1.0));
        const float amount =
            areaShare(areaOut(p, sizeKind.xyz, area), area, how.y, how.z > 0.5) * how.w;
        if (amount == 0.0)
            continue;

        if (kind == 5) { // Hide: they shrink to nothing
            copy.size *= 1.0 - saturate(amount);
            if (amount >= 1.0)
                return false;
            continue;
        }
        if (kind == 4) { // Aim: the front to its middle, or away from there
            const float3 way = -p * sign(amount);
            const float far = length(way);
            if (far < 1e-6)
                continue;
            const float3 front = way / far;
            // Upright by the effector, as far as it can be.
            const float3 up = abs(front.y) < 0.999 ? float3(0, 1, 0) : float3(0, 0, -front.y);
            const float3 right = normalize(cross(up, front));
            const float3 over = cross(front, right);
            // Its own axes in that frame; one turned inside out stays so.
            float3 x = mul((float3x3)toFrame, copy.axes[0]);
            const float3 y = mul((float3x3)toFrame, copy.axes[1]);
            const float3 z = mul((float3x3)toFrame, copy.axes[2]);
            if (dot(cross(x, y), z) < 0.0)
                x = -x;
            const float3x3 there = transpose(float3x3(right, over, front));
            const float4 turn = partOf(turnOf(mul(there, float3x3(x, y, z))),
                                       min(abs(amount), 1.0));
            // Back in the world, about the same axis there.
            const float4 turned =
                float4(mul(transpose((float3x3)toFrame), turn.xyz), turn.w);
            [unroll] for (int axis = 0; axis < 3; ++axis)
                copy.axes[axis] = turnBy(turned, copy.axes[axis]);
            continue;
        }

        const float4 moveColor = asfloat(effectors.Load4(at + 80));
        const float4 turnSeed = asfloat(effectors.Load4(at + 96));
        const float4 scaleRings = asfloat(effectors.Load4(at + 112));
        const float4 pace = asfloat(effectors.Load4(at + 144));
        const uint seed = asuint(turnSeed.w);
        Drive drive;
        drive.move = drive.turn = 1.0;
        drive.grow = drive.tint = 1.0;
        float4 taken = asfloat(effectors.Load4(at + 128));
        if (kind == 1) { // Random
            // A stream of its own: 0 and 1 are where and how they stand.
            Random random = randomOf(number, seed, 2);
            drive.move = float3(next(random), next(random), next(random)) * 2.0 - 1.0;
            drive.turn = float3(next(random), next(random), next(random)) * 2.0 - 1.0;
            drive.grow = next(random) * 2.0 - 1.0;
            drive.tint = next(random);
        } else if (kind == 2) { // Noise
            // From somewhere between its corners, where it is 0: copies as far
            // apart as it is large would all stand on them.
            Random random = randomOf(0, seed, 3);
            const float3 from = float3(next(random), next(random), next(random)) * 61.0;
            const float3 q = p / pace.x + from + float3(0, pace.y, 0);
            drive.move = float3(noiseAt(q).w, noiseAt(q.yzx + 31.7).w, noiseAt(q.zxy + 47.3).w);
            drive.turn = drive.move.yzx;
            drive.grow = drive.move.z;
            drive.tint = saturate(drive.move.x * 0.5 + 0.5);
        } else if (kind == 3) { // Wave: out from its middle, or along its front
            const float far = scaleRings.w > 0.5 ? length(p) : p.z;
            const float wave = sin(6.2831853 * (far / pace.x - pace.y));
            drive.move = drive.turn = wave;
            drive.grow = wave;
            drive.tint = wave * 0.5 + 0.5;
        } else if (kind == 6) { // Sound: as loud as its band
            const uint along = (uint)pace.y, many = (uint)pace.w;
            const uint first = count * 160 + (uint)pace.z * 4;
            const float level =
                along == 0 ? many == 0 ? 0.0 : asfloat(effectors.Load(first + number % many * 4))
                           : levelAt(first, many, (along == 1 ? length(p) : p.z) / pace.x);
            drive.move = drive.turn = level;
            drive.grow = level;
            drive.tint = abs(level);
        } else if (kind == 7) { // Picture: as bright as it is there, in its colour
            // As on a quad that faces the same way (makeQuadGeometry): seen from
            // the front, its left is at +X.
            const float2 uv = 0.5 - p.xy / pace.xy;
            if (any(uv < 0.0) || any(uv > 1.0))
                continue;
            float4 texel = lookAt((uint)pace.z, uv);
            const uint made = (uint)pace.w;
            if ((made & 2) != 0 && texel.a > 0.0)
                texel.rgb /= texel.a;
            const float3 light = (made & 1) != 0 ? max(texel.rgb, 0.0)
                                                 : pow(max(texel.rgb, 0.0), 2.2);
            const float alpha = saturate(texel.a);
            // As one sees it: half as far where it looks half as bright.
            const float bright =
                saturate(pow(dot(light, float3(0.2126, 0.7152, 0.0722)), 1.0 / 2.2)) * alpha;
            drive.move = drive.turn = bright;
            drive.grow = bright;
            drive.tint = alpha;
            taken.rgb *= light;
        }

        copy.position +=
            mul(transpose((float3x3)toFrame), moveColor.xyz * drive.move * amount);
        if (any(turnSeed.xyz != 0.0)) {
            const float4 turn = turnOf(turnSeed.xyz * drive.turn * amount);
            const float3 x = turnBy(turn, float3(1, 0, 0)), y = turnBy(turn, float3(0, 1, 0)),
                         z = turnBy(turn, float3(0, 0, 1));
            const float3 own[3] = copy.axes;
            copy.axes[0] = own[0] * x.x + own[1] * x.y + own[2] * x.z;
            copy.axes[1] = own[0] * y.x + own[1] * y.y + own[2] * y.z;
            copy.axes[2] = own[0] * z.x + own[1] * z.y + own[2] * z.z;
        }
        copy.size *= max(1.0 + (scaleRings.xyz - 1.0) * drive.grow * amount, 0.0);
        copy.color = lerp(copy.color, taken,
                          saturate(moveColor.w * drive.tint * abs(amount)));
    }
    return isNumber(copy.position) && isNumber(copy.size) && any(copy.size > 0.0);
}
