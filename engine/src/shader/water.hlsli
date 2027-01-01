#ifndef PH_WATER_HLSLI
#define PH_WATER_HLSLI

// What the shaders of a water surface have in common.

// Places along the side of a tile of waves (PhWaterWaves::Cells).
#define PH_WAVE_CELLS 256
#define PH_WAVE_TILES 3

// How fast a wave `along` radians a metre goes round, in radians a second, on
// water that deep: by its weight, and the smallest by the skin of the water.
// As PhWaterWaves has it.
float phWavePace(float along, float depth)
{
    return sqrt((9.81 * along + 7.4e-5 * along * along * along) *
                tanh(min(along * depth, 20.0)));
}

#endif // PH_WATER_HLSLI
