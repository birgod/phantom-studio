// What volume_gaps.hlsli says of each block, from what is known of it without
// going through its cells: of a PhVolumeSolver where there is some, and of a
// PhSmokeRecord (PH_GAPS_OF_RECORD) which blocks it has.

[[vk::image_format("rgba16f")]] RWTexture3D<float4> gaps : register(u0, space1);

// As much as a half holds.
void put(uint3 block, float smoke, float warmth)
{
    gaps[block] = float4(min(smoke, 60000.0), min(warmth, 60000.0), 0.0, 0.0);
}

#ifdef PH_GAPS_OF_RECORD

ByteAddressBuffer record : register(t0, space0);

// Must match PhSmokeRecord.cpp's GapsUniform.
cbuffer Params : register(b0, space2)
{
    uint3 smokeCells;
    uint smokeTable; // as volume_unpack.comp.hlsl's
    uint3 flowSize;  // of the texture
    uint flowTable;
    uint ratio; // cells of smoke in one of the flow's
    // One by one: three together would begin at a multiple of 16.
    uint unusedX;
    uint unusedY;
    uint unusedZ;
};

static const int kBlock = 8;

// The most in the blocks from `first` to `last` of a table.
float mostIn(uint table, uint3 size, int3 first, int3 last)
{
    const int3 blocks = int3((size + kBlock - 1) / kBlock);
    first = max(first, 0);
    last = min(last, blocks - 1);
    float most = 0.0;
    int3 at;
    for (at.z = first.z; at.z <= last.z; ++at.z)
        for (at.y = first.y; at.y <= last.y; ++at.y)
            for (at.x = first.x; at.x <= last.x; ++at.x) {
                const uint entry =
                    record.Load((table + at.x + blocks.x * (at.y + blocks.y * at.z)) * 4);
                if (entry != 0)
                    most = max(most, asfloat(record.Load((entry + 4) * 4)));
            }
    return most;
}

[numthreads(4, 4, 4)]
void main(uint3 block : SV_DispatchThreadID)
{
    if (any(block * kBlock >= smokeCells))
        return;
    const int3 at = int3(block);
    // With the cells next to it, which are mixed in.
    const int3 first = at * kBlock / int(ratio) - 1;
    const int3 last = (at + 1) * kBlock / int(ratio) + 1;
    put(block, mostIn(smokeTable, smokeCells, at - 1, at + 1),
        mostIn(flowTable, flowSize, max(first, 0) / kBlock, last / kBlock));
}

#else

#include "volume_cells.hlsli"

ByteAddressBuffer filled : register(t0, space0);
ByteAddressBuffer reaches : register(t1, space0); // volume_blocks.comp.hlsl's

[numthreads(4, 4, 4)]
void main(uint3 block : SV_DispatchThreadID)
{
    const int3 blocks = int3(smokeBlocks());
    if (any(int3(block) >= blocks))
        return;
    const int3 first = max(int3(block) - 1, 0);
    const int3 last = min(int3(block) + 1, blocks - 1);
    bool isAny = false;
    float warmth = 0.0;
    int3 at;
    for (at.z = first.z; at.z <= last.z; ++at.z)
        for (at.y = first.y; at.y <= last.y; ++at.y)
            for (at.x = first.x; at.x <= last.x; ++at.x) {
                const uint which = inRow(uint3(at), uint3(blocks));
                isAny = isAny || filled.Load(4 * which) != 0;
                warmth = max(warmth, asfloat(reaches.Load(8 * which + 4)));
            }
    // How much there is nobody knows: none, or as much as there can be.
    put(block, isAny ? 60000.0 : 0.0, warmth);
}

#endif
