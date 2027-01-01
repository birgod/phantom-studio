#ifndef PH_VOLUME_GAPS_HLSLI
#define PH_VOLUME_GAPS_HLSLI

// A volume's cells in blocks, of which is known how much there may be at the
// most in one and next to it: x smoke, y warmth (volume_gaps.comp.hlsl). What is
// drawn passes by where there is nothing.

// Less than this, of what a metre hides, is not drawn.
static const float kThinnest = 1e-4;

// How many blocks of `side` cells there are.
float3 gapBlocks(float3 cells, float side) { return ceil(cells / side); }

// Where to sample one, in its middle, which is that alone.
float3 gapAt(int3 block, float3 blocks) { return (float3(block) + 0.5) / blocks; }

#endif // PH_VOLUME_GAPS_HLSLI
