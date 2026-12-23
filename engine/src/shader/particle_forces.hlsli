// What the forces about them do to particles (PhParticleSystem::Force). The one
// that includes this declares `forces`, 256 bytes each, and curl(): from the
// space the particles move in to the force's own frame, where a metre is a
// metre, at the frame's start and at its end, the two ways back, three rows
// each; then half its size and its kind, its axis and its area, its strength,
// a wind's grip, its falloff, whether it works outside, and a swirl's size and
// speed.

float3x4 forceRows(uint at)
{
    return float3x4(asfloat(forces.Load4(at)), asfloat(forces.Load4(at + 16)),
                    asfloat(forces.Load4(at + 32)));
}

struct Pull
{
    float3 push; // an acceleration
    float grip;  // how fast the winds take it along, a second, all together
    float3 blow; // each wind's velocity times its grip
    bool ends;
};

// `part`: how far between the frame's start and its end; `now`: in seconds.
Pull pullAt(float3 position, uint count, float part, float now)
{
    Pull pull;
    pull.push = 0;
    pull.grip = 0;
    pull.blow = 0;
    pull.ends = false;
    for (uint i = 0; i < count; ++i) {
        const uint at = i * 256;
        const float3x4 before = forceRows(at);
        const float3x4 to = before + (forceRows(at + 48) - before) * part;
        const float3 p = mul(to, float4(position, 1.0));
        const float4 sizeKind = asfloat(forces.Load4(at + 192));
        const float4 axisArea = asfloat(forces.Load4(at + 208));
        const float4 how = asfloat(forces.Load4(at + 224));
        const uint kind = (uint)sizeKind.w;
        const uint area = (uint)axisArea.w;

        // 0 in the middle, 1 at the edge.
        const float3 q = abs(p) / sizeKind.xyz;
        const float out1 = area == 0 ? 0.0 : area == 1 ? length(q) : max(q.x, max(q.y, q.z));
        const bool outside = how.w > 0.5;
        if (kind == 4) { // Kill
            if (area == 0 || (out1 > 1.0) == outside)
                pull.ends = true;
            continue;
        }
        float share = 1.0;
        if (area != 0) {
            share = how.z > 0.0 ? smoothstep(0.0, 1.0, saturate((1.0 - out1) / how.z))
                                : out1 <= 1.0 ? 1.0 : 0.0;
            if (outside)
                share = 1.0 - share;
        }
        if (share <= 0.0)
            continue;

        const float3 axis = axisArea.xyz;
        float3 way;
        if (kind == 0) { // Attract; fades out where it has no direction
            way = -p / sqrt(dot(p, p) + 1e-4);
        } else if (kind == 1) { // Vortex
            const float3 across = p - axis * dot(axis, p);
            way = cross(axis, across) / sqrt(dot(across, across) + 1e-4);
        } else if (kind == 2) { // Wind
            way = axis;
        } else { // Turbulence
            const float2 swirl = asfloat(forces.Load2(at + 240));
            way = curl(p / swirl.x, now * swirl.y);
        }
        const float3x4 backBefore = forceRows(at + 96);
        const float3x4 back = backBefore + (forceRows(at + 144) - backBefore) * part;
        way = mul((float3x3)back, way) * how.x;
        if (kind == 2) {
            pull.grip += how.y * share;
            pull.blow += way * how.y * share;
        } else {
            pull.push += way * share;
        }
    }
    return pull;
}
