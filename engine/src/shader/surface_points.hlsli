// Places on what a scene shows: on a mesh's surface, or a cloud's points. With
// PH_SURFACE_OF_MESH the includer declares `sourceVertices` (PhMesh3d::Vertex)
// and `sourceTriangles` (PhMeshSurfaceTable).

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
// Somewhere on it, everywhere as likely; in the mesh's own space, its colour as
// authored.
void surfacePointOf(inout Random random, uint triangles, out float3 position,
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
    const float3 a = asfloat(sourceVertices.Load3(corner.x * 48));
    const float3 b = asfloat(sourceVertices.Load3(corner.y * 48));
    const float3 c = asfloat(sourceVertices.Load3(corner.z * 48));
    position = a * weight.x + b * weight.y + c * weight.z;
    normal = asfloat(sourceVertices.Load3(corner.x * 48 + 12)) * weight.x
           + asfloat(sourceVertices.Load3(corner.y * 48 + 12)) * weight.y
           + asfloat(sourceVertices.Load3(corner.z * 48 + 12)) * weight.z;
    if (dot(normal, normal) < 1e-12)
        normal = cross(b - a, c - a);
    color = asfloat(sourceVertices.Load4(corner.x * 48 + 24)) * weight.x
          + asfloat(sourceVertices.Load4(corner.y * 48 + 24)) * weight.y
          + asfloat(sourceVertices.Load4(corner.z * 48 + 24)) * weight.z;
}
#endif
