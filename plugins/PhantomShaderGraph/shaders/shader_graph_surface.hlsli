#ifndef PH_SHADER_GRAPH_SURFACE_HLSLI
#define PH_SHADER_GRAPH_SURFACE_HLSLI

// A graph of a 3D surface: its colours are linear light. With PH_GRAPH_OFFSET it
// moves the vertices, by phGraphOffset, which the generated shader defines; with
// PH_GRAPH_VERTEX this is the vertex shader that does.

// The UV map's, whatever it is wrapped around.
float phGraphAspect() { return 1.0; }

float3 phGraphToSignal(float3 color)
{
    return pow(max(color, 0.0), 1.0 / 2.2);
}
float3 phGraphFromSignal(float3 signal) { return pow(max(signal, 0.0), 2.2); }

#include "facing.hlsli"
#include "environment.hlsli"
#include "normal_map.hlsli"
#include "shader_graph.hlsli"

// Where on the surface the pixel is, in world space.
struct PhGraphPoint
{
    // Before the vertices moved: what is wired into the offset is the same there
    // as in the colours.
    float3 position;
    float3 normal; // normalized; of the surface as it moved
    float3 view;   // to the camera, normalized
    float2 uv;
    float4 color; // the vertex's
    float3 drawn; // where it is seen
    float2 pixel; // of the picture; a vertex has none
    bool front;   // the side that faces outwards; a vertex has none
#ifdef PH_GRAPH_OBJECT
    float4 object[3]; // the rows of the matrix that takes what it is on here
#endif
#ifdef PH_GRAPH_SECOND_UV
    float2 secondUv; // the mesh's; the first where it has none
#endif
};

float phGraphTime() { return phCamera.w; }

// A picture is authored for display; a float texture holds linear light already
// (surface.frag.hlsl's baseColorToLinear).
float4 phGraphColor(float4 sampled, int slot)
{
    if ((phTextures.y >> slot) & 1)
        return sampled;
    return float4(pow(max(sampled.rgb, 0.0), (float3)2.2), sampled.a);
}

float4 phGraphData(float4 sampled, int slot) { return sampled; }

// Where in a picture of all that is around, laid out as an environment's is.
float2 phGraphAroundUv(float3 direction, int layout, Texture2D picture)
{
    if (layout == PH_ENV_CUBEMAP_CROSS)
        return phEnvCubemapCrossUv(direction);
    if (layout == PH_ENV_DOMEMASTER)
        return phEnvDomemasterUv(direction);
    return phEnvDirectionToUv(direction, layout, picture);
}

#ifdef PH_GRAPH_OBJECT
// phGraphPoint's thing: its own space, and the world.

float phGraphObjectTurn(PhGraphPoint at)
{
    return dot(at.object[0].xyz, cross(at.object[1].xyz, at.object[2].xyz));
}

float3 phGraphObjectOrigin(PhGraphPoint at)
{
    return float3(at.object[0].w, at.object[1].w, at.object[2].w);
}

float3 phGraphObjectScale(PhGraphPoint at)
{
    return float3(
        length(float3(at.object[0].x, at.object[1].x, at.object[2].x)),
        length(float3(at.object[0].y, at.object[1].y, at.object[2].y)),
        length(float3(at.object[0].z, at.object[1].z, at.object[2].z)));
}

float3 phGraphFromObject(PhGraphPoint at, float3 way)
{
    return float3(dot(at.object[0].xyz, way), dot(at.object[1].xyz, way),
                  dot(at.object[2].xyz, way));
}

// What is squashed flat has no way back: none then.
float3 phGraphToObject(PhGraphPoint at, float3 way)
{
    const float3 x = at.object[0].xyz;
    const float3 y = at.object[1].xyz;
    const float3 z = at.object[2].xyz;
    const float turn = phGraphObjectTurn(at);
    if (abs(turn) < 1e-30)
        return 0.0;
    return (cross(y, z) * way.x + cross(z, x) * way.y + cross(x, y) * way.z) /
           turn;
}

// Normals stay at a right angle to what they are of.
float3 phGraphNormalFromObject(PhGraphPoint at, float3 normal)
{
    const float3 x = at.object[0].xyz;
    const float3 y = at.object[1].xyz;
    const float3 z = at.object[2].xyz;
    const float3 turned = float3(dot(cross(y, z), normal),
                                 dot(cross(z, x), normal),
                                 dot(cross(x, y), normal));
    return phGraphNormalize(phGraphObjectTurn(at) < 0.0 ? -turned : turned,
                            normal);
}

float3 phGraphNormalToObject(PhGraphPoint at, float3 normal)
{
    return phGraphNormalize(at.object[0].xyz * normal.x +
                                at.object[1].xyz * normal.y +
                                at.object[2].xyz * normal.z,
                            normal);
}
#endif

#ifdef PH_GRAPH_OFFSET
// How far a vertex there moves; no camera is known.
float3 phGraphOffset(PhGraphPoint at);

float3 phGraphWithin(float3 offset, float reach)
{
    const float size = length(offset);
    return size > reach ? offset * (reach / size) : offset;
}
#endif

#ifdef PH_GRAPH_VERTEX

#ifdef PH_GRAPH_OBJECT
#define PH_SURFACE_OBJECT 1
#endif
#ifdef PH_GRAPH_SECOND_UV
#define PH_SURFACE_UV2 1
#endif

// Reads all that the generated shader declares.
float3 phGraphDeclared();

float3 phSurfaceOffset(float3 position, float3 normal, float2 uv, float4 color,
                       float4x4 model
#ifdef PH_GRAPH_SECOND_UV
                       , float2 secondUv
#endif
                       )
{
    PhGraphPoint at;
    at.position = position;
    at.normal = normal;
    at.view = 0.0;
    at.uv = uv;
    at.color = color;
    at.drawn = position;
    at.pixel = 0.0;
    at.front = true;
#ifdef PH_GRAPH_OBJECT
    at.object[0] = model[0];
    at.object[1] = model[1];
    at.object[2] = model[2];
#endif
#ifdef PH_GRAPH_SECOND_UV
    at.secondUv = secondUv;
#endif
    const float3 offset = phGraphOffset(at);
    // Never so for a surface.
    if (phTextures.w != 0)
        return offset + phGraphDeclared();
    return offset;
}

#else

// surface_vertex.hlsli's outputs.
struct PhGraphInput
{
    float3 position : TEXCOORD0;
    float3 normal : TEXCOORD1;
    float2 uv : TEXCOORD2;
    float4 color : TEXCOORD3;
#ifdef PH_GRAPH_SECOND_UV
    float2 secondUv : TEXCOORD8;
#endif
#ifdef PH_GRAPH_OFFSET
    float3 rest : TEXCOORD4;
#endif
#ifdef PH_GRAPH_OBJECT
    nointerpolation float4 objectX : TEXCOORD5;
    nointerpolation float4 objectY : TEXCOORD6;
    nointerpolation float4 objectZ : TEXCOORD7;
#endif
    float4 pixel : SV_Position;
    bool front : SV_IsFrontFace;
};

#ifdef PH_GRAPH_OFFSET
// The point `way` further along the surface, as everything on it changes there,
// and how far that is once both have moved, over how far it was.
float3 phGraphAlong(PhGraphPoint at, float3 here, float3 way, float3 normal,
                    float2 uv, float2 secondUv, float4 color)
{
    // Along the smooth surface, not the flat triangle.
    way -= at.normal * dot(at.normal, way);
    const float size = max(length(way), 1e-12);
    // No finer than a float can tell what the graph works out apart.
    const float steps = clamp(5e-4 / size, 1.0, 100.0);
    PhGraphPoint next = at;
    next.position += way * steps;
    next.normal = phGraphNormalize(at.normal + normal * steps, at.normal);
    next.uv += uv * steps;
#ifdef PH_GRAPH_SECOND_UV
    next.secondUv += secondUv * steps;
#endif
    next.color += color * steps;
    return way / size + (phGraphOffset(next) - here) / (size * steps);
}

// The way the surface faces once it has moved, worked out at the pixel: a vertex
// knows of none beside it.
float3 phGraphMovedNormal(PhGraphPoint at)
{
    const float3 here = phGraphOffset(at);
    const float3 wayX = ddx(at.position);
    const float3 wayY = ddy(at.position);
#ifdef PH_GRAPH_SECOND_UV
    const float2 second = at.secondUv;
#else
    const float2 second = 0.0;
#endif
    const float3 x = phGraphAlong(at, here, wayX, ddx(at.normal), ddx(at.uv),
                                  ddx(second), ddx(at.color));
    const float3 y = phGraphAlong(at, here, wayY, ddy(at.normal), ddy(at.uv),
                                  ddy(second), ddy(at.color));
    const float3 normal = phGraphNormalize(cross(x, y), at.normal);
    return dot(cross(wayX, wayY), at.normal) < 0.0 ? -normal : normal;
}
#endif

#ifdef PH_GRAPH_CUTOUT
#include "mark_share.hlsli"

// Whether a point of so much opacity is there: past the cutoff, and in one of a
// view's masks (PhGraphMaterial3dResource::shareShader) as often as it covers
// it. phParams.z: which picture of them; w: 1 for those, with 2 it covers all of
// it, with 4 its far side is not drawn, with 8 that is the near one, mirrored.
// phTextures.z: a number of its own.
bool phGraphIsThere(PhGraphInput input, float alpha)
{
    if (alpha < phParams.x)
        return false;
    const uint marks = (uint)phParams.w;
    if (marks == 0)
        return true;
    if ((marks & 4) != 0 && input.front == ((marks & 8) != 0))
        return false;
    uint number = pcg((uint)phTextures.z);
#ifdef PH_GRAPH_OBJECT
    number = pcg(asuint(input.objectX.w) ^
                 pcg(asuint(input.objectY.w) ^ pcg(asuint(input.objectZ.w) ^ number)));
#endif
    return (marks & 2) != 0 ||
        phIsMarked(alpha, input.pixel.xy, number ^ (input.front ? 1u : 0u), (uint)phParams.z);
}
#endif

PhGraphPoint phGraphPoint(PhGraphInput input)
{
    PhGraphPoint at;
    at.normal = normalize(input.normal);
    at.view = normalize(phCamera.xyz - input.position);
    at.uv = input.uv;
#ifdef PH_GRAPH_SECOND_UV
    at.secondUv = input.secondUv;
#endif
    at.color = input.color;
    at.drawn = input.position;
    at.pixel = input.pixel.xy;
#ifdef PH_GRAPH_OBJECT
    at.object[0] = input.objectX;
    at.object[1] = input.objectY;
    at.object[2] = input.objectZ;
    // Its matrix says which way round it is, but not that it is laid out flat.
    const float facing = max(phParams.y, phGraphObjectTurn(at) < 0.0 ? 1.0 : 0.0);
#else
    // Not told where its shadow is drawn, which is not lit.
    const float facing = phParams.y;
#endif
    at.front = phIsOutside(input.front, facing);
#ifdef PH_GRAPH_OFFSET
    at.position = input.rest;
    at.normal = phGraphMovedNormal(at);
#else
    at.position = input.position;
#endif
    return at;
}

// A normal for the light that falls on the side that is seen: turned over with
// the surface seen from behind, unless the graph has done so.
float3 phGraphSeenNormal(PhGraphPoint at, float3 normal)
{
    return at.front || dot(normal, at.normal) < 0.0 ? normal : -normal;
}

// A normal map's normal in world space.
float3 phGraphNormalMap(PhGraphPoint at, float2 uv, float3 sampled,
                        float strength)
{
    float3 lean = phNormalOf(sampled);
    lean.xy *= strength;
    return phLeantNormal(at.normal, at.drawn, uv, lean);
}

// phAlongTexture's.
float3x3 phGraphAlongTexture(PhGraphPoint at)
{
    return phAlongTexture(at.normal, at.drawn, at.uv);
}

// The way the surface would face were it so many metres higher at each pixel
// (Mikkelsen, Bump Mapping Unparametrized Surfaces on the GPU).
float3 phGraphHeightNormal(PhGraphPoint at, float height)
{
    const float3 x = ddx(at.drawn);
    const float3 y = ddy(at.drawn);
    const float3 across = cross(y, at.normal);
    const float3 down = cross(at.normal, x);
    const float area = dot(x, across);
    const float3 rise = ddx(height) * across + ddy(height) * down;
    return phGraphNormalize(
        at.normal * abs(area) - (area < 0.0 ? -rise : rise), at.normal);
}

// phGraphAroundUv's from pixel to pixel, by how the direction changes: its own
// jumps where the picture begins again, and from one side of a cube to another.
float4 phGraphAroundWays(float3 direction, int layout)
{
    const float angle =
        max(length(ddx(direction)), length(ddy(direction))) / PH_ENV_PI;
    if (layout == PH_ENV_CUBEMAP_CROSS)
        return float4(angle * 0.5, 0.0, 0.0, angle * 2.0 / 3.0);
    if (layout == PH_ENV_DOMEMASTER)
        return float4(angle, 0.0, 0.0, angle);
    // Towards the poles it is drawn out.
    const float around = sqrt(saturate(1.0 - direction.y * direction.y));
    return float4(min(angle * 0.5 / max(around, 1e-3), 0.5), 0.0, 0.0, angle);
}

// Where on a texture that is seen at `uv` which goes down behind the surface by
// up to `depth` metres: its white is level with it, its black the lowest.
float2 phGraphParallax(PhGraphPoint at, float3 view, Texture2D heights,
                       SamplerState samples, float2 uv, float depth, int steps)
{
    const float4 ways = float4(ddx(uv), ddy(uv));
    const float3 x = ddx(at.drawn);
    const float3 y = ddy(at.drawn);
    const float3 across = cross(y, at.normal);
    const float3 down = cross(at.normal, x);
    const float area = dot(x, across);
    if (abs(area) < 1e-20)
        return uv;
    // Along the surface, for each metre the line of sight goes in. At a grazing
    // angle no further than a depth of its own makes sense of.
    const float facing = dot(at.normal, view);
    const float3 way = (at.normal * facing - view) / max(facing, 0.05);
    const float2 shift =
        (ways.xy * dot(way, across) + ways.zw * dot(way, down)) / area * depth;
    const float stride = 1.0 / (float)steps;
    float above = 1.0 - phGraphRead(heights, samples, uv, ways).r;
    float gone = 0.0;
    [loop] for (int i = 0; i < steps && above > 0.0; ++i)
    {
        const float next = gone + stride;
        const float left =
            1.0 - phGraphRead(heights, samples, uv + shift * next, ways).r -
            next;
        // Between the two the ground is taken to be straight.
        if (left <= 0.0)
            return uv + shift * (gone + stride * above / (above - left));
        above = left;
        gone = next;
    }
    return uv + shift * gone;
}

#ifdef PH_GRAPH_VIEW
// phView: PhShaderGraphProgram::tellsView.

// Where in the picture the pixel is, 0 to 1 from its top left.
float2 phGraphScreen(PhGraphPoint at)
{
    return (at.pixel - phView[1].xy) / phView[1].zw;
}

// Metres to a place, along the way the view looks.
float phGraphAhead(float3 place)
{
    return dot(phView[0].xyz, place) + phView[0].w;
}

// The place so far ahead that is seen there in the picture.
float3 phGraphSeen(float2 screen, float ahead)
{
    const float3 ray =
        phView[2].xyz + screen.x * phView[3].xyz + screen.y * phView[4].xyz;
    return phView[2].w > 0.5 ? ray + phView[0].xyz * ahead
                             : phCamera.xyz + ray * ahead;
}
#endif

#ifdef PH_GRAPH_DEPTH
// With nothing there: further than anything is.
static const float kPhGraphFar = 1e6;

// Metres to the opaque thing seen there in the picture, along the way the view
// looks. Beyond the picture it is as at its edge.
float phGraphBehind(float2 screen)
{
    if (phView[3].w < 0.5)
        return kPhGraphFar;
    const float2 pixel = clamp(screen * phView[1].zw, 0.5, phView[1].zw - 0.5);
    const float metres =
        phSceneDepth.Load(int3(phView[1].xy + pixel, 0)).r;
    return metres > 0.0 ? metres : kPhGraphFar;
}
#endif

#ifdef PH_GRAPH_COLOR
// Where in the picture a place is seen.
float2 phGraphOnScreen(float3 place)
{
    const float ahead = max(phGraphAhead(place), 1e-3);
    const float3 ray = (phView[2].w > 0.5 ? place - phView[0].xyz * ahead
                                          : (place - phCamera.xyz) / ahead) -
                       phView[2].xyz;
    return float2(dot(ray, phView[3].xyz) / dot(phView[3].xyz, phView[3].xyz),
                  dot(ray, phView[4].xyz) / dot(phView[4].xyz, phView[4].xyz));
}

// What is behind the surface, as light: what is seen there in the picture,
// blurred by so much of its height. The air before the surface is in it already
// and comes over the surface once more, so that is taken out.
float3 phGraphSceneColor(PhGraphPoint at, float2 screen, float blur)
{
    if (phView[4].w < 0.5)
        return 0.0;
    screen = saturate(screen);
    float3 light;
    const float pixels = blur * phView[1].w;
    if (pixels < 0.05)
    {
        light = phSceneColor.SampleLevel(phSceneColorSampler, screen, 0.0).rgb;
    }
    else
    {
        // A Gaussian of that deviation, by places evenly over a disk, each of
        // a copy whose texels are as wide as they are apart.
        const int kPlaces = 24;
        const float level = log2(max(pixels * 0.75, 1.0));
        const float2 deviation =
            blur * float2(phView[1].w / phView[1].z, 1.0);
        float total = 0.0;
        light = 0.0;
        [loop] for (int i = 0; i < kPlaces; ++i)
        {
            const float far = 2.2 * sqrt((i + 0.5) / kPlaces);
            float2 way;
            sincos(i * 2.39996323, way.y, way.x);
            const float weight = exp(-0.5 * far * far);
            light += phSceneColor.SampleLevel(
                phSceneColorSampler, saturate(screen + way * far * deviation),
                level).rgb * weight;
            total += weight;
        }
        light /= total;
    }
    const float cover = phFogCoverOf(at.drawn);
    return cover > 0.0 ? max(light - phFogLightOf(at.drawn) * cover, 0.0) /
                             max(1.0 - cover, 1e-3)
                       : light;
}

#ifdef PH_GRAPH_DEPTH
// Where what is seen through the surface is, when the light is bent as it goes
// in and leaves again `thickness` metres on.
float2 phGraphRefracted(PhGraphPoint at, float3 normal, float ior,
                        float thickness)
{
    const float2 own = phGraphScreen(at);
    const float3 way =
        phView[2].w > 0.5 ? phView[0].xyz : -at.view;
    if (dot(normal, way) > 0.0)
        normal = -normal;
    const float3 bent = refract(way, normal, 1.0 / max(ior, 1.0));
    const float2 there = phGraphOnScreen(at.drawn + bent * thickness);
    // Not what is before the surface, which stands in the way there.
    return phGraphBehind(saturate(there)) < phGraphAhead(at.drawn) ? own : there;
}
#endif
#endif

#if defined(PH_SURFACE_TRANSMISSION) || defined(PH_SURFACE_SUBSURFACE)
// phSpots: PhShaderGraphProgram::SpotRows. Where in the picture it starts is
// said apart, for what is drawn before starts at its corner.
#include "view_spot.hlsli"

PhSpotView phGraphSpotView(float2 corner)
{
    PhSpotView view;
    view.rows[0] = phSpots[0];
    view.rows[1] = phSpots[1];
    view.rows[2] = phSpots[2];
    view.rows[3] = phView[0];
    view.area = float4(corner, phView[1].zw);
    return view;
}
#endif

#ifdef PH_SURFACE_TRANSMISSION
#define PH_BEHIND_IS_DECLARED 1
#define behindMap phSceneColor
#define behindSmp phSceneColorSampler
#define behindDepthMap phSceneDepth
#define behindDepthSmp phSceneDepthSampler
#include "transmission.hlsli"
#include "pbr_inside.hlsli"

// What a surface comes to that light goes through (phShadeThrough).
float4 phGraphThrough(PhGraphPoint at, PhPbrSurface surface, float3 color,
                      float depth, float thickness, float disperses, float alpha)
{
    // One that only adds its light lets none pass.
    if (phSpots[3].z < 0.5)
    {
        surface.transmission = 0.0;
        surface.behind = 0.0;
        surface.pane = 0.0;
        surface.paneLeaves = 0.0;
        const float3 seen = phFogged(phShadePbr(surface, at.drawn, at.view), at.drawn);
        return phBlended(seen, phShine, at.drawn, alpha);
    }
    const bool isThere =
        phSpots[3].w > 0.5 && phView[3].w > 0.5 && phView[4].w > 0.5;
    return phShadeThrough(surface, phGraphSpotView(phView[1].xy), isThere, color,
                          depth, thickness, disperses, at.drawn, at.view,
                          phSpots[3].y > 0.5 ? alpha : 1.0);
}
#endif

#ifdef PH_SURFACE_SUBSURFACE
#include "subsurface.hlsli"
#include "pbr_inside.hlsli"

// Or into and out beside (phShadeScattering).
float4 phGraphScattering(PhGraphPoint at, PhPbrSurface surface, float3 color,
                         float3 radius, float alpha)
{
    return phShadeScattering(surface, phGraphSpotView((float2)0.0),
                             phSpots[3].x > 0.5 && phSpots[3].w > 0.5, color,
                             radius, at.drawn, at.view, alpha);
}
#endif

#endif // PH_GRAPH_VERTEX

#endif // PH_SHADER_GRAPH_SURFACE_HLSLI
