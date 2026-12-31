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
    // Looking along -z the right hand is -x: left handed, as a cube's -Z face
    // has it, and as a photograph's right is the world's right.
    float u = atan2(-dir.x, -dir.z) / (2.0 * PH_ENV_PI) + 0.5;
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

// ── The other way round ──────────────────────────────────────────────────────
//
// Where a point in the image looks, which is what a camera writing one of these
// layouts needs. Inverses of the three above, so a panorama rendered here reads
// back as the same panorama when it is used as an environment.
//
// `valid` is false where the layout does not cover a direction at all: the
// corners of a domemaster, the four blank cells of a cross.

// Also what the prefilter passes use: they rasterize an equirectangular image
// and need the direction each of its texels stands for.
float3 phEnvEquirectangularDirection(float2 uv)
{
    float phi = (uv.x - 0.5) * 2.0 * PH_ENV_PI;
    float theta = uv.y * PH_ENV_PI;
    float sinTheta = sin(theta);
    return float3(-sinTheta * sin(phi), cos(theta), -sinTheta * cos(phi));
}

float3 phEnvCubemapCrossDirection(float2 uv, out bool valid)
{
    float2 grid = uv * float2(4.0, 3.0);
    float2 cell = floor(grid);
    float2 f = (grid - cell) * 2.0 - 1.0; // [-1,1] within the face

    valid = true;
    if (cell.y == 1.0)
    {
        if (cell.x == 0.0)
            return float3(-1.0, -f.y, f.x);   // -X
        if (cell.x == 1.0)
            return float3(f.x, -f.y, 1.0);    // +Z
        if (cell.x == 2.0)
            return float3(1.0, -f.y, -f.x);   // +X
        return float3(-f.x, -f.y, -1.0);      // -Z
    }
    if (cell.x == 1.0)
    {
        if (cell.y == 0.0)
            return float3(f.x, 1.0, f.y);     // +Y
        return float3(f.x, -1.0, -f.y);       // -Y
    }

    // One of the four cells the cross leaves blank.
    valid = false;
    return float3(0.0, 1.0, 0.0);
}

float3 phEnvDomemasterDirection(float2 uv, out bool valid)
{
    float2 p = (uv - 0.5) * 2.0; // [-1,1], the disc inscribed in the image
    float r = length(p);
    valid = r <= 1.0;
    if (!valid)
        return float3(0.0, 1.0, 0.0);

    float theta = r * 0.5 * PH_ENV_PI; // 0 at the zenith, pi/2 at the rim
    float phi = atan2(p.y, p.x);
    float sinTheta = sin(theta);
    return float3(sinTheta * cos(phi), cos(theta), sinTheta * sin(phi));
}

float3 phEnvUvToDirection(float2 uv, int layout, out bool valid)
{
    valid = true;
    if (layout == PH_ENV_CUBEMAP_CROSS)
        return phEnvCubemapCrossDirection(uv, valid);
    if (layout == PH_ENV_DOMEMASTER)
        return phEnvDomemasterDirection(uv, valid);
    return phEnvEquirectangularDirection(uv);
}

// Turning the sky. Applied where the environment is read rather than baked
// into the prefiltered maps, so a rotation costs nothing to change.
float3 phEnvRotateAboutY(float3 v, float angle)
{
    float s = sin(angle);
    float c = cos(angle);
    return float3(c * v.x + s * v.z, v.y, -s * v.x + c * v.z);
}

// Whether a layout has anything to say about `dir`.
//
// An environment covers every direction by construction -- it is the whole
// surroundings, and phEnvDirectionToUv clamps the ones a layout does not
// literally hold. A projector is the other way round: a dome lens throws
// nothing below its horizon, and clamping there would smear the rim of the
// image across everything behind it.
bool phEnvDirectionCovered(float3 dir, int layout)
{
    if (layout == PH_ENV_DOMEMASTER)
        return dir.y >= 0.0;
    return true;
}

float2 phEnvDirectionToUv(float3 dir, int layout)
{
    if (layout == PH_ENV_CUBEMAP_CROSS)
        return phEnvCubemapCrossUv(dir);
    if (layout == PH_ENV_DOMEMASTER)
        return phEnvDomemasterUv(dir);
    return phEnvEquirectangularUv(dir);
}

// The same in a picture whose sampler may repeat it: past a pole would come the
// other one, and half of that be in the row next to it.
float2 phEnvDirectionToUv(float3 dir, int layout, Texture2D picture)
{
    float2 uv = phEnvDirectionToUv(dir, layout);
    if (layout == PH_ENV_CUBEMAP_CROSS || layout == PH_ENV_DOMEMASTER)
        return uv;
    float2 size;
    picture.GetDimensions(size.x, size.y);
    uv.y = clamp(uv.y, 0.5 / size.y, 1.0 - 0.5 / size.y);
    return uv;
}

#endif // PH_ENVIRONMENT_HLSLI
