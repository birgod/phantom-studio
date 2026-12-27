#ifndef PH_MARK_SHARE_HLSLI
#define PH_MARK_SHARE_HLSLI

// What covers a point in part is in the masks in as many of its pictures as
// that is of all (PhViewPasses::mark): each is of one thing at a point, and
// the nearest that is there has it. As many as a power of two hold the share
// exactly, near enough, and what several cover together as well: the numbers
// are Sobol's first, shuffled and scrambled for each (Burley 2020).

#include "particle_hash.hlsli"

uint phScrambled(uint reversed, uint seed)
{
    reversed += seed;
    reversed ^= reversed * 0x6c50b47cu;
    reversed ^= reversed * 0xb82f1e52u;
    reversed ^= reversed * 0xc7afe638u;
    reversed ^= reversed * 0x8d22f6e6u;
    return reversed;
}

// Whether what covers `share` of `pixel` is there in the `picture`th one.
// `number` tells it from the others that lie over each other.
bool phIsMarked(float share, float2 pixel, uint number, uint picture)
{
    if (share >= 1.0)
        return true;
    const uint seed = pcg(number ^ pcg((uint)pixel.x ^ pcg((uint)pixel.y)));
    const uint order = phScrambled(reversebits(picture), seed);
    const uint place = reversebits(phScrambled(reversebits(order), pcg(seed)));
    return (place >> 8) * (1.0 / 16777216.0) < share;
}

#endif // PH_MARK_SHARE_HLSLI
