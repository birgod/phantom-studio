// Bends a skinned mesh's vertices by its joints into a vertex buffer the draw
// passes read as any mesh (PhSkinComponent3d's GPU path; the CPU path in
// PhSkinComponent3d::deform is the same computation and the reference).
//
// Vertices are PhMesh3d::Vertex, 48 bytes: position (0), normal (12), colour
// (24), texture coordinate (40). An influence is 24 bytes: four 16-bit joint
// indices in two words, then four float weights. A joint is 144 bytes: its
// matrix from the bind pose (four columns), its turn and move as a unit dual
// quaternion (real x y z w, dual x y z w), and what is left of its matrix, the
// scale (three columns, each padded to four).

ByteAddressBuffer sourceVertices : register(t0, space0);
ByteAddressBuffer influences : register(t1, space0);
ByteAddressBuffer joints : register(t2, space0);
RWByteAddressBuffer skinned : register(u0, space1);

cbuffer Params : register(b0, space2)
{
    uint vertexCount;
    uint method; // 0 linear, 1 dual quaternion
    uint jointCount;
    uint firstJoint; // of all that the buffer has
};

static const uint kJointStride = 144;

float4 column(uint joint, uint offset)
{
    return asfloat(joints.Load4((firstJoint + joint) * kJointStride + offset));
}

float4x4 jointMatrix(uint joint)
{
    const float4 c0 = column(joint, 0);
    const float4 c1 = column(joint, 16);
    const float4 c2 = column(joint, 32);
    const float4 c3 = column(joint, 48);
    return float4x4(c0.x, c1.x, c2.x, c3.x,
                    c0.y, c1.y, c2.y, c3.y,
                    c0.z, c1.z, c2.z, c3.z,
                    c0.w, c1.w, c2.w, c3.w);
}

float3x3 jointScale(uint joint)
{
    const float3 c0 = column(joint, 96).xyz;
    const float3 c1 = column(joint, 112).xyz;
    const float3 c2 = column(joint, 128).xyz;
    return float3x3(c0.x, c1.x, c2.x,
                    c0.y, c1.y, c2.y,
                    c0.z, c1.z, c2.z);
}

float4 quatMul(float4 a, float4 b)
{
    return float4(a.w * b.xyz + b.w * a.xyz + cross(a.xyz, b.xyz),
                  a.w * b.w - dot(a.xyz, b.xyz));
}

float3 rotate(float4 q, float3 v)
{
    return v + 2.0 * cross(q.xyz, cross(q.xyz, v) + q.w * v);
}

float3x3 inverseTranspose(float3x3 m)
{
    const float3 a = m[0], b = m[1], c = m[2]; // rows
    const float3 r0 = cross(b, c), r1 = cross(c, a), r2 = cross(a, b);
    const float det = dot(a, r0);
    if (abs(det) < 1e-12)
        return m;
    return float3x3(r0, r1, r2) / det;
}

[numthreads(64, 1, 1)]
void main(uint3 id : SV_DispatchThreadID)
{
    const uint i = id.x;
    if (i >= vertexCount)
        return;
    const uint at = i * 48;
    float3 position = asfloat(sourceVertices.Load3(at));
    float3 normal = asfloat(sourceVertices.Load3(at + 12));
    const uint4 color = sourceVertices.Load4(at + 24);
    const uint2 texCoord = sourceVertices.Load2(at + 40);

    const uint2 packed = influences.Load2(i * 24);
    const float4 weights = asfloat(influences.Load4(i * 24 + 8));
    const uint index[4] = {packed.x & 0xffff, packed.x >> 16,
                           packed.y & 0xffff, packed.y >> 16};

    float total = 0.0;
    if (method == 0) {
        float4x4 blend = (float4x4)0;
        for (uint k = 0; k < 4; ++k) {
            if (weights[k] <= 0.0 || index[k] >= jointCount)
                continue;
            blend += weights[k] * jointMatrix(index[k]);
            total += weights[k];
        }
        if (total > 0.0) {
            blend /= total;
            position = mul(blend, float4(position, 1.0)).xyz;
            const float3 n = mul((float3x3)blend, normal);
            normal = dot(n, n) > 1e-20 ? normalize(n) : n;
        }
    } else {
        float4 real = 0.0, dual = 0.0;
        float3x3 scale = (float3x3)0;
        float4 pivot = 0.0;
        bool first = true;
        for (uint k = 0; k < 4; ++k) {
            if (weights[k] <= 0.0 || index[k] >= jointCount)
                continue;
            const float4 r = column(index[k], 64);
            const float4 d = column(index[k], 80);
            if (first) {
                pivot = r;
                first = false;
            }
            // The same turn either way round: all on the side of the first.
            const float side = dot(pivot, r) < 0.0 ? -weights[k] : weights[k];
            real += side * r;
            dual += side * d;
            scale += weights[k] * jointScale(index[k]);
            total += weights[k];
        }
        const float length = sqrt(dot(real, real));
        if (total > 0.0 && length > 1e-10) {
            scale /= total;
            const float4 q = real / length;
            const float4 d = dual / length;
            const float3 t = 2.0 * quatMul(d, float4(-q.xyz, q.w)).xyz;
            position = rotate(q, mul(scale, position)) + t;
            const float3 n = rotate(q, mul(inverseTranspose(scale), normal));
            normal = dot(n, n) > 1e-20 ? normalize(n) : n;
        }
    }

    skinned.Store3(at, asuint(position));
    skinned.Store3(at + 12, asuint(normal));
    skinned.Store4(at + 24, color);
    skinned.Store2(at + 40, texCoord);
}
