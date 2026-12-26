#ifndef PH_FACING_HLSLI
#define PH_FACING_HLSLI

// Whether the outside of a surface is seen, from which way round its triangle
// is drawn. `facing` (PhMaterialRenderContext::facing): 1 where it is mirrored,
// which turns its triangles round, and 2 where it is laid out flat, always seen
// from outside.
bool phIsOutside(bool front, float facing)
{
    return facing > 1.5 || front == (facing < 0.5);
}

#endif // PH_FACING_HLSLI
