#ifndef PH_FUR_HLSLI
#define PH_FUR_HLSLI

// What the shaders of a fur have in common (PhFur). Points along a guide:
// PhFurRoots::Knots.
static const uint kKnots = 8;

// A point of a strand, 16 bytes: where it is in the world, and how far up in the
// fur, 0 to 1. And of each strand, 32 bytes: the way the skin faces there, how
// long it is (0: none), its colour, half as bright and for a display, and its
// own number.

#endif // PH_FUR_HLSLI
