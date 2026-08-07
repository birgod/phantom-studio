#ifndef PH_ENVIRONMENT_HLSLI
#define PH_ENVIRONMENT_HLSLI

// Mapping between a world direction and a point in an environment image.
//
// Every layout is a 2D texture, deliberately: that is what a camera renders
// into, what a video decodes to and what a webcam delivers, so an environment
// can be any of those and not only a file. A cube map arrives as a cross laid
// out in one image, which is how they are shipped anyway.

#define PH_ENV_EQUIRECTANGULAR 0
#define PH_ENV_CUBEMAP_CROSS 1
#define PH_ENV_DOMEMASTER 2

static const float PH_ENV_PI = 3.14159265359;

// Latitude/longitude. u wraps around Y, v runs from the zenith down.
float2 phEnvEquirectangularUv(float3 dir)
{
    float u = atan2(dir.x, -dir.z) / (2.0 * PH_ENV_PI) + 0.5;
    float v = acos(clamp(dir.y, -1.0, 1.0)) / PH_ENV_PI;
    return float2(u, v);
}

// Horizontal cross, 4 columns x 3 rows:
//
//        +Y
//   -X   +Z   +X   -Z
//        -Y
//
// The dominant axis picks the face, the other two give the coordinate on it.
float2 phEnvCubemapCrossUv(float3 dir)
{
    float3 a = abs(dir);
    float2 uv;
    float2 cell; // column, row of the face in the cross

    if (a.x >= a.y && a.x >= a.z)
    {
        float s = 1.0 / a.x;
        if (dir.x > 0.0)
        {
            uv = float2(-dir.z, -dir.y) * s;
            cell = float2(2.0, 1.0);
        }
        else
        {
            uv = float2(dir.z, -dir.y) * s;
            cell = float2(0.0, 1.0);
        }
    }
    else if (a.y >= a.z)
    {
        float s = 1.0 / a.y;
        if (dir.y > 0.0)
        {
            uv = float2(dir.x, dir.z) * s;
            cell = float2(1.0, 0.0);
        }
        else
        {
            uv = float2(dir.x, -dir.z) * s;
            cell = float2(1.0, 2.0);
        }
    }
    else
    {
        float s = 1.0 / a.z;
        if (dir.z > 0.0)
        {
            uv = float2(dir.x, -dir.y) * s;
            cell = float2(1.0, 1.0);
        }
        else
        {
            uv = float2(-dir.x, -dir.y) * s;
            cell = float2(3.0, 1.0);
        }
    }

    // [-1,1] on the face -> [0,1], then into the cross cell. Inset by half a
    // texel's worth of the cell so bilinear taps cannot reach the neighbour.
    float2 faceUv = clamp(uv * 0.5 + 0.5, 0.001, 0.999);
    return (cell + faceUv) / float2(4.0, 3.0);
}

// Domemaster: an angular fisheye of the upper hemisphere, inscribed in the
// image. The zenith is the centre and the horizon is the rim, which is how
// planetarium and dome content is authored.
float2 phEnvDomemasterUv(float3 dir)
{
    float theta = acos(clamp(dir.y, -1.0, 1.0)); // 0 at the zenith
    float r = saturate(theta / (0.5 * PH_ENV_PI)) * 0.5;
    float phi = atan2(dir.z, dir.x);
    return float2(0.5 + r * cos(phi), 0.5 + r * sin(phi));
}

// Turning the sky. Applied where the environment is read rather than baked
// into the prefiltered maps, so a rotation costs nothing to change.
float3 phEnvRotateAboutY(float3 v, float angle)
{
    float s = sin(angle);
    float c = cos(angle);
    return float3(c * v.x + s * v.z, v.y, -s * v.x + c * v.z);
}

float2 phEnvDirectionToUv(float3 dir, int layout)
{
    if (layout == PH_ENV_CUBEMAP_CROSS)
        return phEnvCubemapCrossUv(dir);
    if (layout == PH_ENV_DOMEMASTER)
        return phEnvDomemasterUv(dir);
    return phEnvEquirectangularUv(dir);
}

// The inverse, for the prefilter passes: they rasterize an equirectangular
// image and need the direction each of its texels stands for.
float3 phEnvEquirectangularDirection(float2 uv)
{
    float phi = (uv.x - 0.5) * 2.0 * PH_ENV_PI;
    float theta = uv.y * PH_ENV_PI;
    float sinTheta = sin(theta);
    return float3(sinTheta * sin(phi), cos(theta), -sinTheta * cos(phi));
}

#endif // PH_ENVIRONMENT_HLSLI
