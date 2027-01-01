#ifndef PH_VOLUME_CELLS_HLSLI
#define PH_VOLUME_CELLS_HLSLI

// The cells of a PhVolumeSolver, and the blocks of them that are worked out.

cbuffer Volume : register(b0, space2)
{
    uint3 flowCells;
    uint ratio;
    float cellSize; // metres
    float timeStep;
    uint isClosed; // walls all round; otherwise the air is free to go
    uint sourceCount;
    float3 up;    // of length 1
    float lift;   // metres per second squared, for a temperature of 1
    float weight; // the same for a density of 1, downward
    float flowKept; // what a step leaves
    float heatKept;
    float smokeKept;
    uint forceCount;
    uint colliderCount;
    // Where between the colliders' and the forces' last places and those they
    // are at the step ends, and how much of that way goes by a second.
    float part;
    float pace;
    float swirl; // how much of the turning the cells lose is given back
    float turbulence; // metres per second squared
    float turbulenceSize; // of a swirl, in metres
    float turbulenceSpeed;
    float now; // seconds since the start
    uint isSharp; // what spreads as it goes along is put back
    uint isSparse; // the air is worked out near smoke and warmth alone
    float unusedVolume;
};

// From the box's middle, in metres.
float3 metresAt(float3 place)
{
    return (place - 0.5 * float3(flowCells)) * cellSize;
}

// Less smoke than this, or warmth, is none: what the air takes along would
// otherwise spread out for ever, ever thinner. Just above the least that half a
// float holds, 6e-8: with 1e-5, a puff blown along for a second lost 0.4 %.
static const float kLeast = 1e-7;
// Of this much one sees nothing, and the air is not worked out for it.
static const float kLeastSeen = 1e-3;

// Most of a box is empty. Of the smoke, blocks of 4 of the flow's cells each way
// are worked out, and only those it may get to; of the air, blocks of 8, the one
// texel more included (volume_blocks.comp.hlsl).
static const uint kSmokeBlock = 4;
static const uint kAirBlock = 8;
uint3 smokeBlocks() { return (flowCells + kSmokeBlock - 1) / kSmokeBlock; }
uint3 airBlocks() { return (flowCells + kAirBlock) / kAirBlock; }

uint inRow(uint3 block, uint3 blocks)
{
    return block.x + blocks.x * (block.y + blocks.y * block.z);
}

// Groups in a row: a GPU need not take more than 65535.
static const uint kRow = 32768;

// A list has how many blocks are in it, and then each: 10 bits for each way, and
// what is to be done there.
static const uint kThere = 1; // otherwise it is only cleared
static const uint kInner = 2; // of the air: with pressure

uint packed(uint3 block, uint what)
{
    return block.x | (block.y << 10) | (block.z << 20) | (what << 30);
}

#ifdef PH_LISTED
ByteAddressBuffer listed : register(PH_LISTED, space0);

// Of the group at hand, where each block is for `each` of them: false for one
// past the last. `part` is which of the block's groups it is.
bool listedBlock(uint3 group, uint each, out uint3 block, out uint what, out uint part)
{
    const uint at = group.x + kRow * group.y;
    part = at % each;
    const bool isIn = at / each < listed.Load(0);
    const uint entry = isIn ? listed.Load(4 + 4 * (at / each)) : 0;
    block = uint3(entry, entry >> 10, entry >> 20) & 1023;
    what = entry >> 30;
    return isIn;
}

// For groups of 4 cells each way. False where there is nothing to write. All of
// the air is not on a list: in their order its cells are read much faster.
bool airCell(uint3 group, uint3 inGroup, out uint3 cell, out uint what)
{
    if (!isSparse) {
        cell = 4 * group + inGroup;
        what = kThere | kInner;
        return true;
    }
    uint3 block;
    uint part;
    const bool isIn = listedBlock(group, 8, block, what, part);
    cell = block * kAirBlock + 4 * uint3(part & 1, (part >> 1) & 1, part >> 2) + inGroup;
    return isIn;
}

bool smokeCell(uint3 group, uint3 inGroup, out uint3 cell, out uint what)
{
    uint3 block;
    uint part;
    const bool isIn = listedBlock(group, ratio * ratio * ratio, block, what, part);
    cell = 4 * (block * ratio + uint3(part % ratio, part / ratio % ratio, part / (ratio * ratio))) +
           inGroup;
    return isIn && all(cell < flowCells * ratio);
}
#endif

#endif // PH_VOLUME_CELLS_HLSLI
