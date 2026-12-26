#ifndef PH_LAID_OUT_HLSLI
#define PH_LAID_OUT_HLSLI

// A matrix to the picture whose last row is nothing puts all things nowhere. It
// says that they are laid out flat instead (PhUvCameraComponent3d): each point
// where its texture coordinates are, moved aside by the last column. A model
// matrix multiplied onto it changes none of that.
bool phIsLaidOut(float4x4 toPicture) { return !any(toPicture[3]); }

float4 phLaidOut(float4x4 toPicture, float2 uv)
{
    return float4(uv.x * 2.0 - 1.0 + toPicture[0].w,
                  1.0 - uv.y * 2.0 + toPicture[1].w, 0.5, 1.0);
}

#endif // PH_LAID_OUT_HLSLI
