// How much of each cell of a PhVolumeSolver is in one of its sources that is
// many small balls: points, particles, or places all over a mesh. Each adds
// its share to the cells it reaches, in whole numbers, which come to the same
// in whatever order the GPU gets round to them.

#define PH_SHARE_ONE 1024.0
#define PH_SHARE_SPEED 512.0

#ifdef PH_SCATTER_CLEAR

RWByteAddressBuffer smokeShares : register(u0, space1);
RWByteAddressBuffer flowShares : register(u1, space1);

cbuffer Params : register(b0, space2)
{
    // In sixteen bytes.
    uint smokeSize;
    uint flowSize;
    uint across; // threads in a row of them
    uint unused;
};

[numthreads(64, 1, 1)]
void main(uint3 id : SV_DispatchThreadID)
{
    const uint i = id.x + id.y * across;
    if (i < smokeSize)
        smokeShares.Store4(i * 16, 0);
    if (i < flowSize)
        flowShares.Store4(i * 16, 0);
}

#else

#include "particle_hash.hlsli"
#include "points.hlsli"

#ifdef PH_SCATTER_SURFACE
#define PH_SURFACE_OF_MESH
ByteAddressBuffer sourceVertices : register(t0, space0);
ByteAddressBuffer sourceTriangles : register(t1, space0);
#else
// PhPointCloud::PackedPoint, or points.hlsli's.
ByteAddressBuffer sourcePoints : register(t0, space0);
#endif
#include "surface_points.hlsli"

// Of a cell of smoke, how much of it is in; of one of the flow the same, after
// how fast that goes, times it.
RWByteAddressBuffer smokeShares : register(u0, space1);
RWByteAddressBuffer flowShares : register(u1, space1);
// Of each block (volume_cells.hlsli), a bit for each source that is in it.
RWByteAddressBuffer marks : register(u2, space1);

cbuffer Params : register(b0, space2)
{
    // From the source's own space to the box's, in metres round its middle.
    float4x4 toBox;
    uint3 flowCells;
    uint ratio;
    float cellSize; // the flow's, in metres
    float reach;    // a ball's radius, in metres
    float softness; // of its edge, as a part of that
    float along;    // how fast it goes: of its own speed, or along its normal
    uint count;     // how many balls
    uint stride;    // points from one to the next
    uint triangles;
    uint layout; // the points are in full, or the vertices packed
    uint mark;   // the source's bit
    uint unusedParamsX;
    uint unusedParamsY;
    uint unusedParamsZ;
};

struct Ball
{
    float3 middle; // in the box, in metres from its corner
    float3 speed;
    float reach;
    float share;
};

// False where there is none.
bool ballOf(uint i, out Ball ball)
{
    ball.speed = 0.0;
    ball.reach = reach;
    ball.share = 1.0;
    float3 position;
#ifdef PH_SCATTER_SURFACE
    // The same places on it at each step.
    Random random = randomOf(i, 0, 0);
    float3 normal;
    float4 color;
    surfacePointOf(random, triangles, layout != 0, position, normal, color);
    normal = turnNormal(toBox, normal);
    ball.speed = along * normal / max(length(normal), 1e-20);
#else
    const uint which = i * stride;
    if (layout != 0) {
        const Point on = loadPoint(sourcePoints, which);
        if (!(on.size > 0.0))
            return false;
        position = on.position;
        ball.speed = along * mul((float3x3)toBox, on.velocity);
        ball.share = saturate(on.color.a);
    } else {
        position = asfloat(sourcePoints.Load3(which * 20));
    }
#endif
    ball.middle = mul(toBox, float4(position, 1.0)).xyz +
                  0.5 * float3(flowCells) * cellSize;
    return isNumber(ball.middle) && isNumber(ball.speed);
}

// The cells of `size` metres it may be in, and none outside the box.
void cellsOf(Ball ball, float size, uint3 cells, out int3 first, out int3 last)
{
    const float far = ball.reach + 0.5 * max(softness * ball.reach, size);
    const float3 end = float3(cells);
    first = int3(clamp(floor((ball.middle - far) / size), 0.0, end));
    last = int3(clamp(ceil((ball.middle + far) / size), 0.0, end)) - 1;
}

uint shareIn(Ball ball, int3 cell, float size)
{
    const float away = length((float3(cell) + 0.5) * size - ball.middle) - ball.reach;
    const float share = saturate(0.5 - away / max(softness * ball.reach, size));
    return (uint)(share * ball.share * PH_SHARE_ONE + 0.5);
}

[numthreads(64, 1, 1)]
void main(uint3 id : SV_DispatchThreadID)
{
    Ball ball;
    if (id.x >= count || !ballOf(id.x, ball))
        return;
    int3 first, last, cell;

    // A ball smaller than a cell could miss the middles of all of them; one of
    // more than three takes too long.
    const uint3 smokeCells = flowCells * ratio;
    const float fine = cellSize / float(ratio);
    ball.reach = clamp(reach, fine, 3.0 * fine);
    cellsOf(ball, fine, smokeCells, first, last);
    for (cell.z = first.z; cell.z <= last.z; ++cell.z)
        for (cell.y = first.y; cell.y <= last.y; ++cell.y)
            for (cell.x = first.x; cell.x <= last.x; ++cell.x) {
                const uint share = shareIn(ball, cell, fine);
                if (share == 0)
                    continue;
                smokeShares.InterlockedAdd(
                    4 * (cell.x + smokeCells.x * (cell.y + smokeCells.y * cell.z)), share);
                const uint3 blocks = (flowCells + 3) / 4, block = uint3(cell) / (4 * ratio);
                const uint at = 4 * (block.x + blocks.x * (block.y + blocks.y * block.z));
                uint before;
                if ((marks.Load(at) & mark) == 0)
                    marks.InterlockedOr(at, mark, before);
            }

    ball.reach = max(ball.reach, cellSize);
    // Beyond which the sum of many could run over.
    const float3 speed = clamp(ball.speed, -64.0, 64.0);
    cellsOf(ball, cellSize, flowCells, first, last);
    for (cell.z = first.z; cell.z <= last.z; ++cell.z)
        for (cell.y = first.y; cell.y <= last.y; ++cell.y)
            for (cell.x = first.x; cell.x <= last.x; ++cell.x) {
                const uint share = shareIn(ball, cell, cellSize);
                if (share == 0)
                    continue;
                const uint at = 16 * (cell.x + flowCells.x * (cell.y + flowCells.y * cell.z));
                flowShares.InterlockedAdd(at + 12, share);
                if (along == 0.0)
                    continue;
                const int3 moved = int3(round(speed * (float(share) / PH_SHARE_ONE) * PH_SHARE_SPEED));
                flowShares.InterlockedAdd(at, asuint(moved.x));
                flowShares.InterlockedAdd(at + 4, asuint(moved.y));
                flowShares.InterlockedAdd(at + 8, asuint(moved.z));
            }
}

#endif
