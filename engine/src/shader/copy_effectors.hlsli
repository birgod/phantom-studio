// What the effectors about them do to the copies of a mesh
// (PhMeshCopies::Effector). The one that includes this has particle_hash,
// gradient_noise and points.hlsli before it, and declares the pictures, what
// springs remember, which of the effectors work now, and `effectors`, 416 bytes
// each: from the world to the effector's own frame, where a metre is a metre,
// three rows; half its size and its kind; its area, falloff, how it
// grows (areaShare), and its strength; how far it moves them and how much of its colour
// they take; how it turns them, in radians, and its seed; how it sizes them and
// whether its waves are rings; its colour, as light; and how large the noise or
// a wave is and how far it has gone on. Of a sound the size is followed by how
// its bands lie, which number its first is of those after the effectors, and how
// many there are; of a picture there are how wide and high it is, which one, and
// 1 where it holds linear light plus 2 where its colour is scaled by its alpha.
// From byte 160 on there is its falloff's curve.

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

// The copy's turn in the space `to` takes it to. One that is inside out has none
// of its own: that of its mirror image.
float4 turnIn(float3x3 to, Placed copy)
{
    float3 x = mul(to, copy.axes[0]);
    const float3 y = mul(to, copy.axes[1]), z = mul(to, copy.axes[2]);
    if (!(dot(x, x) > 0.0 && dot(y, y) > 0.0 && dot(z, z) > 0.0))
        return float4(0, 0, 0, 1);
    if (dot(cross(x, y), z) < 0.0)
        x = -x;
    return turnOf(transpose(float3x3(x, y, z)));
}

float4 undone(float4 q) { return float4(-q.xyz, q.w); }

void turnCopy(inout Placed copy, float4 turn)
{
    [unroll] for (int axis = 0; axis < 3; ++axis)
        copy.axes[axis] = turnBy(turn, copy.axes[axis]);
}

float stepped(float x, float by) { return by > 0.0 ? floor(x / by + 0.5) * by : x; }

// To the nearest of the steps along and about the effector's axes. False where
// it is too small for the smallest size.
bool quantise(inout Placed copy, float3 p, float3x3 toFrame, float3 move, float3 turn, float size,
              float share)
{
    const float3 there = float3(stepped(p.x, move.x), stepped(p.y, move.y), stepped(p.z, move.z));
    copy.position += mul(transpose(toFrame), (there - p) * share);
    if (any(turn > 0.0)) {
        const float4 now = turnIn(toFrame, copy);
        const float3 x = turnBy(now, float3(1, 0, 0)), y = turnBy(now, float3(0, 1, 0)),
                     z = turnBy(now, float3(0, 0, 1));
        // As PhQuaternion::toEulerYXZ has it.
        const float s = clamp(-z.y, -1.0, 1.0);
        const float3 angles = abs(s) > 1.0 - 1e-6
            ? float3(asin(s), atan2(-x.z, x.x), 0.0)
            : float3(asin(s), atan2(z.x, z.z), atan2(x.y, y.y));
        const float4 to = turnOf(float3(stepped(angles.x, turn.x), stepped(angles.y, turn.y),
                                        stepped(angles.z, turn.z)));
        const float4 way = partOf(turnAfter(to, undone(now)), share);
        // Back in the world, about the same axis there.
        turnCopy(copy, float4(mul(transpose(toFrame), way.xyz), way.w));
    }
    // By its longest side: it keeps its shape.
    const float longest = max(copy.size.x, max(copy.size.y, copy.size.z));
    if (size > 0.0 && longest > 0.0)
        copy.size *= lerp(1.0, stepped(longest, size) / longest, share);
    return any(copy.size > 0.0);
}

// Takes `x` and how fast it goes on by the time that has passed, while what
// pulls it went evenly on `from` one place `to` another. `by`: what of how far
// off and how fast it was is left, worked out for a constant pull
// (PhMeshCopies.cpp); `pace`: for how long it trails behind, and 1 over the
// time, 0 for none.
void springOn(inout float3 x, inout float3 speed, float3 from, float3 to, float4 by, float2 pace)
{
    if (pace.y <= 0.0)
        return;
    const float3 pull = (to - from) * pace.y;
    const float3 behind = pull * pace.x;
    const float3 off = x - from + behind, rate = speed - pull;
    x = to - behind + off * by.x + rate * by.y;
    speed = off * by.z + rate * by.w + pull;
}

// Whether what is remembered under a number is this copy's: on particles a
// slot may have gone to another one since.
bool isKnown(uint number, uint stamp)
{
    if ((part.w & 1) != 0 || stamp != part.z - 1)
        return false;
    if ((part.w & 2) == 0)
        return true;
    const uint age = (number * counts.z + counts.y - were.x) % counts.y;
    return age >= were.y && age < were.z;
}

// Goes after where it should be. `which`: where it is remembered, by the `nth`
// spring.
void spring(inout Placed copy, uint number, uint which, uint nth, float4 by, float2 pace,
            float share)
{
    const uint at = (nth * were.w + which) * 96;
    const float4 turnTo = turnIn(float3x3(1, 0, 0, 0, 1, 0, 0, 0, 1), copy);
    float3 position = copy.position, speed = 0, size = copy.size, growth = 0, spin = 0;
    float4 turn = turnTo;
    const float4 a = asfloat(states.Load4(at));
    if (isKnown(number, asuint(a.w))) {
        const float4 b = asfloat(states.Load4(at + 16)), c = asfloat(states.Load4(at + 32)),
                     d = asfloat(states.Load4(at + 48));
        turn = asfloat(states.Load4(at + 64));
        spin = asfloat(states.Load3(at + 80));
        position = a.xyz;
        speed = b.xyz;
        size = float3(b.w, c.w, d.w);
        growth = d.xyz;
        springOn(position, speed, c.xyz, copy.position, by, pace);
        springOn(size, growth, copy.size, copy.size, by, pace);
        // The turn that is left to do, about one axis, the short way round.
        float4 left = turnAfter(turn, undone(turnTo));
        left = left.w < 0.0 ? -left : left;
        const float s = length(left.xyz);
        float3 off = s > 1e-7 ? left.xyz * (2.0 * atan2(s, left.w) / s) : left.xyz * 2.0;
        springOn(off, spin, 0, 0, by, pace);
        const float angle = length(off);
        turn = normalize(turnAfter(
            angle > 1e-7 ? float4(off * (sin(angle * 0.5) / angle), cos(angle * 0.5))
                         : float4(off * 0.5, 1.0),
            turnTo));
    }
    // What is no number would never be one again.
    const bool whole = isNumber(position) && isNumber(speed) && isNumber(size) &&
                       isNumber(growth) && isNumber(turn.xyz) && isNumber(spin);
    states.Store4(at, uint4(asuint(position), whole ? part.z : 0));
    states.Store4(at + 16, asuint(float4(speed, size.x)));
    states.Store4(at + 32, asuint(float4(copy.position, size.y)));
    states.Store4(at + 48, asuint(float4(growth, size.z)));
    states.Store4(at + 64, asuint(turn));
    states.Store4(at + 80, asuint(float4(spin, 0)));
    if (!whole)
        return;
    copy.position = lerp(copy.position, position, share);
    copy.size = max(lerp(copy.size, size, share), 0.0);
    turnCopy(copy, partOf(turnAfter(turn, undone(turnTo)), share));
}

#if defined(PH_COPIES_AGAIN)
float4x4 rowsOf(ByteAddressBuffer from, uint i)
{
    return float4x4(asfloat(from.Load4(i * 64)), asfloat(from.Load4(i * 64 + 16)),
                    asfloat(from.Load4(i * 64 + 32)), float4(0, 0, 0, 1));
}

// The turn that took a copy from one place to another.
float4 turnFrom(Placed was, Placed now)
{
    float3x3 m = 0;
    [unroll] for (int k = 0; k < 3; ++k) {
        if (!(dot(was.axes[k], was.axes[k]) > 0.0 && dot(now.axes[k], now.axes[k]) > 0.0))
            return float4(0, 0, 0, 1);
        m[0] += now.axes[k].x * was.axes[k];
        m[1] += now.axes[k].y * was.axes[k];
        m[2] += now.axes[k].z * was.axes[k];
    }
    return turnOf(m);
}

// What was done to the `i`th and to those up to `reach` before and after it, the
// near counting more, is evened out: not where they stand, so that a row stays
// as long as it is and those at the end of one do not go to the next.
void smoothOut(inout Placed copy, uint i, int reach, float share)
{
    const Placed was = placedOf(rowsOf(rest, i), 0);
    const float4 own = turnFrom(was, copy);
    float3 move = 0, grow = 0;
    float4 turn = 0, color = 0;
    float all = 0;
    for (int k = -reach; k <= reach; ++k) {
        const int j = (int)i + k;
        if (j < 0 || j >= (int)counts.x)
            continue;
        const float4x4 rows = rowsOf(copies, j);
        if (!(any(rows[0].xyz != 0.0) || any(rows[1].xyz != 0.0) || any(rows[2].xyz != 0.0)))
            continue;
        const float weight = 1.0 - abs((float)k) / (float)(reach + 1);
        const Placed now = placedOf(rows, asfloat(copies.Load4(j * 64 + 48)));
        const Placed before = placedOf(rowsOf(rest, j), 0);
        const float4 q = turnFrom(before, now);
        move += (now.position - before.position) * weight;
        grow += now.size / max(before.size, 1e-20) * weight;
        turn += (dot(q, own) < 0.0 ? -q : q) * weight;
        color += now.color * weight;
        all += weight;
    }
    if (all <= 0.0)
        return;
    copy.position = lerp(copy.position, was.position + move / all, share);
    copy.size = lerp(copy.size, was.size * grow / all, share);
    copy.color = lerp(copy.color, color / all, share);
    if (dot(turn, turn) > 1e-12)
        turnCopy(copy, partOf(turnAfter(normalize(turn), undone(own)), share));
}
#endif

// Those that work now, one after the other, on the `number`th copy, which is the
// `place`th of those there are now and remembered as the `which`th. False when
// it is not shown any more.
bool affect(inout Placed copy, uint number, uint which, uint place)
{
    const uint count = how.w;
    for (uint i = part.x; i < part.y; ++i) {
        const uint at = i * 416;
        const float3x4 toFrame = float3x4(asfloat(effectors.Load4(at)),
                                          asfloat(effectors.Load4(at + 16)),
                                          asfloat(effectors.Load4(at + 32)));
        const float4 sizeKind = asfloat(effectors.Load4(at + 48));
        const float4 how = asfloat(effectors.Load4(at + 64));
        const uint kind = (uint)sizeKind.w;
        const uint area = (uint)how.x;
        const float3 p = mul(toFrame, float4(copy.position, 1.0));
        const float amount =
            areaShare(areaOut(p, sizeKind.xyz, area), area, how.y, (uint)how.z, effectors, at + 160) *
            how.w;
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

        if (kind >= 8) {
            const float share = saturate(amount);
            const float4 a = asfloat(effectors.Load4(at + 80)), b = asfloat(effectors.Load4(at + 96)),
                         c = asfloat(effectors.Load4(at + 112)),
                         d = asfloat(effectors.Load4(at + 144));
            if (kind == 8 && !quantise(copy, p, (float3x3)toFrame, a.xyz, b.xyz, c.x, share))
                return false;
            // One there is no room for does nothing.
            if (kind == 9 && d.z >= 0.0)
                spring(copy, number, which, (uint)d.z, c, d.xy, share);
#if defined(PH_COPIES_AGAIN)
            if (kind == 10)
                smoothOut(copy, place, (int)c.x, share);
#endif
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
            const uint first = count * 416 + (uint)pace.z * 4;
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
