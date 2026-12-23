// The lines from each point to those nearest it (PhPointLinks), found in a
// grid of them. Each two are joined once, by the one with the lower number,
// which has room for `counts.y` lines of 40 bytes: where it begins and ends,
// each with its colour as four halves. One that leads nowhere has none.

#include "points.hlsli"

ByteAddressBuffer points : register(t0, space0);
#define PH_GRID_POINTS t1
#define PH_GRID_PLACES t2
#include "point_grid.hlsli"
#include "surface_points.hlsli"

RWByteAddressBuffer lines : register(u0, space1);

cbuffer Params : register(b0, space2)
{
    // x: how many points; y: lines of each at most; z: the grid's places, less
    // one; w: the points are in full.
    uint4 counts;
    // x: how far one reaches; y: a factor on the alpha; z: they are all white.
    float4 how;
};

#define MOST 8

struct End
{
    float3 position;
    float4 color;
    bool there;
};

End endAt(uint i)
{
    End end;
    if (counts.w != 0) {
        const float4 positionSize = asfloat(points.Load4(i * 80));
        end.position = positionSize.xyz;
        end.color = asfloat(points.Load4(i * 80 + 32));
        end.there = positionSize.w > 0.0;
    } else {
        end.position = asfloat(points.Load3(i * 20));
        end.color = unpackColor(points.Load(i * 20 + 12));
        end.there = isNumber(end.position);
    }
    if (how.z != 0.0)
        end.color.rgb = 1.0;
    return end;
}

void put(uint at, float3 position, float4 color)
{
    const uint4 halves = f32tof16(color);
    lines.Store4(at, uint4(asuint(position), halves.x | (halves.y << 16)));
    lines.Store(at + 16, halves.z | (halves.w << 16));
}

[numthreads(64, 1, 1)]
void main(uint3 id : SV_DispatchThreadID)
{
    const uint number = id.x;
    if (number >= counts.x)
        return;
    const uint most = min(counts.y, MOST);
    const float reach = how.x;
    const End from = endAt(number);

    // The nearest first.
    float apart[MOST];
    uint others[MOST];
    uint found = 0;
    uint i;
    for (i = 0; i < MOST; ++i) {
        apart[i] = reach;
        others[i] = 0;
    }
    if (from.there) {
        const int3 middle = cubeOf(from.position, reach);
        for (uint which = 0; which < 27; ++which) {
            const Cube cube = cubeRound(middle, which, counts.z);
            for (i = 0; i < cube.count; ++i) {
                Neighbour other;
                uint at;
                if (!neighbourIn(cube, i, reach, other, at) || other.number <= number)
                    continue;
                const float far = distance(from.position, other.position);
                if (far >= apart[most - 1])
                    continue;
                uint place = most - 1;
                while (place > 0 && apart[place - 1] > far) {
                    apart[place] = apart[place - 1];
                    others[place] = others[place - 1];
                    --place;
                }
                apart[place] = far;
                others[place] = other.number;
                found = min(found + 1, most);
            }
        }
    }
    for (i = 0; i < most; ++i) {
        const uint at = (number * most + i) * 40;
        if (i >= found) {
            put(at, 0, 0);
            put(at + 20, 0, 0);
            continue;
        }
        // The longer the fainter, to nothing where it would break.
        const float fade = saturate(1.0 - apart[i] / reach) * how.y;
        const End to = endAt(others[i]);
        put(at, from.position, from.color * float4(1, 1, 1, fade));
        put(at + 20, to.position, to.color * float4(1, 1, 1, fade));
    }
}
