// Where the joints of each copy of a mesh are, by what each of them plays
// (PhCopyPoses): up to four moments of the clips there are, mixed.

// Each clip's frames, and in each the joints, 64 bytes: how it is turned, where
// it is, and what is left of its matrix without those, row by row.
ByteAddressBuffer frames : register(t0, space0);
// From the mesh as it was bound to each joint, three rows.
ByteAddressBuffer binds : register(t1, space0);
// Of each copy four times: two frames, how far it is from the one to the other,
// and how much of a say it has.
ByteAddressBuffer plays : register(t2, space0);
RWByteAddressBuffer poses : register(u0, space1);

cbuffer Params : register(b0, space2)
{
    // x: copies; y: joints; z: where the first copy's begin.
    uint4 counts;
};

struct Joint
{
    float4 turn;
    float3 at;
    float3x3 rest;
};

Joint jointAt(uint frame, uint joint)
{
    const uint from = (frame * counts.y + joint) * 64;
    const float4 b = asfloat(frames.Load4(from + 16));
    const float4 c = asfloat(frames.Load4(from + 32));
    const float4 d = asfloat(frames.Load4(from + 48));
    Joint found;
    found.turn = asfloat(frames.Load4(from));
    found.at = b.xyz;
    found.rest = float3x3(b.w, c.x, c.y, c.z, c.w, d.x, d.y, d.z, d.w);
    return found;
}

float3x3 matrixOf(float4 q)
{
    const float3 d = q.xyz * 2.0;
    const float xx = q.x * d.x, yy = q.y * d.y, zz = q.z * d.z;
    const float xy = q.x * d.y, xz = q.x * d.z, yz = q.y * d.z;
    const float wx = q.w * d.x, wy = q.w * d.y, wz = q.w * d.z;
    return float3x3(1.0 - yy - zz, xy - wz, xz + wy,
                    xy + wz, 1.0 - xx - zz, yz - wx,
                    xz - wy, yz + wx, 1.0 - xx - yy);
}

[numthreads(64, 1, 1)]
void main(uint3 id : SV_DispatchThreadID)
{
    const uint copy = id.x, joint = id.y;
    if (copy >= counts.x)
        return;
    Joint mixed;
    mixed.turn = 0.0;
    mixed.at = 0.0;
    mixed.rest = (float3x3)0.0;
    float total = 0.0;
    for (uint i = 0; i < 4; ++i) {
        const uint4 play = plays.Load4((copy * 4 + i) * 16);
        const float between = asfloat(play.z), weight = asfloat(play.w);
        if (weight <= 0.0)
            continue;
        for (uint end = 0; end < 2; ++end) {
            const float say = weight * (end == 0 ? 1.0 - between : between);
            if (say <= 0.0)
                continue;
            const Joint one = jointAt(end == 0 ? play.x : play.y, joint);
            // The same turn either way round: the one on the side of those
            // there are.
            mixed.turn += dot(mixed.turn, one.turn) < 0.0 ? -say * one.turn : say * one.turn;
            mixed.at += say * one.at;
            mixed.rest += say * one.rest;
            total += say;
        }
    }
    const uint to = counts.z + (copy * counts.y + joint) * 48;
    if (total <= 0.0) {
        poses.Store4(to, asuint(float4(1, 0, 0, 0)));
        poses.Store4(to + 16, asuint(float4(0, 1, 0, 0)));
        poses.Store4(to + 32, asuint(float4(0, 0, 1, 0)));
        return;
    }
    const float3x3 turned = mul(matrixOf(mixed.turn / max(length(mixed.turn), 1e-12)),
                                mixed.rest / total);
    const float3 at = mixed.at / total;
    const float4x4 bind = float4x4(asfloat(binds.Load4(joint * 48)),
                                   asfloat(binds.Load4(joint * 48 + 16)),
                                   asfloat(binds.Load4(joint * 48 + 32)), float4(0, 0, 0, 1));
    const float4x4 pose = mul(float4x4(float4(turned[0], at.x), float4(turned[1], at.y),
                                       float4(turned[2], at.z), float4(0, 0, 0, 1)), bind);
    poses.Store4(to, asuint(pose[0]));
    poses.Store4(to + 16, asuint(pose[1]));
    poses.Store4(to + 32, asuint(pose[2]));
}
