// Points by the cube of space each is in (PhPointGrid), for one to find those
// near it without going through all: the 27 cubes round it hold every one
// within a cube's side. Cubes share the places of a table by a hash of where
// they are, so a place may hold others' points as well.
//
// The points are in order of their place, and in one place of their number, 32
// bytes each: position and number, velocity and one unused. A place is 8
// bytes: where its points begin and where they end, both 0 for none. Those that
// are not there come after all others, with the number kNobody.

#include "particle_hash.hlsli"

// Of the points of one place, how many are looked at: evenly picked from more,
// each then counting for as many as it stands for.
static const uint kMostLookedAt = 32;
static const uint kNobody = 0xffffffff;

int3 cubeOf(float3 position, float side)
{
    return (int3)floor(clamp(position / side, -1e9, 1e9));
}

// `mask`: how many places there are, a power of two of 64 at least, less one.
// Blocks of 4 cubes each way lie together: near one another in memory is what
// is looked at together.
uint placeOfCube(int3 cube, uint mask)
{
    const int3 block = cube >> 2;
    const uint3 part = (uint3)cube & 3;
    const uint hash = pcg((uint)block.x ^ pcg((uint)block.y ^ pcg((uint)block.z)));
    return ((hash << 6) & mask) | part.x | (part.y << 2) | (part.z << 4);
}

#ifdef PH_GRID_POINTS
ByteAddressBuffer gridPoints : register(PH_GRID_POINTS, space0);
ByteAddressBuffer gridPlaces : register(PH_GRID_PLACES, space0);

// The points of one cube.
struct Cube
{
    int3 at;
    uint begin;
    uint count;    // looked at
    float each;    // how many each stands for
};

// The `which`th of the 27 round `middle`.
Cube cubeRound(int3 middle, uint which, uint mask)
{
    Cube cube;
    cube.at = middle + int3(which % 3, which / 3 % 3, which / 9) - 1;
    const uint2 span = gridPlaces.Load2(placeOfCube(cube.at, mask) * 8);
    const uint held = span.y - span.x;
    cube.begin = span.x;
    cube.count = min(held, kMostLookedAt);
    cube.each = held > kMostLookedAt ? held / (float)kMostLookedAt : 1.0;
    return cube;
}

struct Neighbour
{
    float3 position;
    uint number;
};

// False for one of another cube that shares the place: that one is met there,
// if at all.
bool neighbourIn(Cube cube, uint i, float side, out Neighbour other, out uint at)
{
    at = (cube.begin + (uint)(i * cube.each)) * 32;
    const uint4 bits = gridPoints.Load4(at);
    other.position = asfloat(bits.xyz);
    other.number = bits.w;
    return all(cubeOf(other.position, side) == cube.at);
}

float3 velocityOfNeighbour(uint at)
{
    return asfloat(gridPoints.Load3(at + 16));
}
#endif
