#ifndef PH_TILES_HLSLI
#define PH_TILES_HLSLI

// The column and row of tile `index` in a grid of `columns`, both whole.
//
// ⚠️ Not fmod(index, columns) and floor(index / columns): a GPU may divide by
// multiplying with a rounded reciprocal. On AMD's, 3 / 3 comes to a hair under
// one and its floor to 0, so the first tile of a row is looked for past the end
// of the row before. Half a tile on, no quotient is near a whole number.
float2 phTileAt(float index, float columns)
{
    float row = floor((index + 0.5) / columns);
    return float2(index - row * columns, row);
}

#endif // PH_TILES_HLSLI
