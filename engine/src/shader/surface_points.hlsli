// Places on what a scene shows: on a mesh's surface, or a cloud's points. With
// PH_VERTICES_OF_MESH the includer declares `sourceVertices`
// (PhMeshVertexLayout), with PH_SURFACE_OF_MESH `sourceTriangles`, too
// (PhMeshSurfaceTable).

float4 unpackColor(uint c)
{
    return float4(c & 0xff, (c >> 8) & 0xff, (c >> 16) & 0xff, c >> 24) / 255.0;
}

// A normal as `m` leaves it: at a right angle to what it was at one to.
float3 turnNormal(float4x4 m, float3 n)
{
    const float3 a = m[0].xyz, b = m[1].xyz, c = m[2].xyz;
    const float3 turned = float3(dot(cross(b, c), n), dot(cross(c, a), n), dot(cross(a, b), n));
    return dot(a, cross(b, c)) < 0.0 ? -turned : turned;
}

#ifdef PH_SURFACE_OF_MESH
#define PH_VERTICES_OF_MESH
#endif

#ifdef PH_VERTICES_OF_MESH
struct MeshVertex
{
    float3 position;
    float3 normal;
    float4 color;
};

// `isPacked`: PhPackedMeshVertex, else PhMesh3d::Vertex.
MeshVertex meshVertexAt(uint i, bool isPacked)
{
    MeshVertex v;
    if (isPacked) {
        v.position = asfloat(sourceVertices.Load3(i * 32));
        const int2 n = asint(sourceVertices.Load2(i * 32 + 12));
        v.normal = float3((n.x << 16) >> 16, n.x >> 16, (n.y << 16) >> 16) / 32767.0;
        v.color = unpackColor(sourceVertices.Load(i * 32 + 20));
    } else {
        v.position = asfloat(sourceVertices.Load3(i * 48));
        v.normal = asfloat(sourceVertices.Load3(i * 48 + 12));
        v.color = asfloat(sourceVertices.Load4(i * 48 + 24));
    }
    return v;
}
#endif

#ifdef PH_SURFACE_OF_MESH
// Somewhere on it, everywhere as likely; in the mesh's own space, its colour as
// authored.
void surfacePointOf(inout Random random, uint triangles, bool isPacked, out float3 position,
                    out float3 normal, out float4 color)
{
    // The first triangle whose share of the area reaches a number drawn from
    // all 32 bits: a mesh may have more triangles than a float tells apart.
    random.state = pcg(random.state);
    uint low = 0, high = triangles - 1;
    while (low < high) {
        const uint middle = (low + high) / 2;
        if (sourceTriangles.Load(middle * 16 + 12) < random.state)
            low = middle + 1;
        else
            high = middle;
    }
    const uint3 corner = sourceTriangles.Load3(low * 16);
    float3 weight;
    const float r = sqrt(next(random));
    const float s = next(random);
    weight = float3(1.0 - r, r * (1.0 - s), r * s);
    const MeshVertex a = meshVertexAt(corner.x, isPacked);
    const MeshVertex b = meshVertexAt(corner.y, isPacked);
    const MeshVertex c = meshVertexAt(corner.z, isPacked);
    position = a.position * weight.x + b.position * weight.y + c.position * weight.z;
    normal = a.normal * weight.x + b.normal * weight.y + c.normal * weight.z;
    if (dot(normal, normal) < 1e-12)
        normal = cross(b.position - a.position, c.position - a.position);
    color = a.color * weight.x + b.color * weight.y + c.color * weight.z;
}
#endif
