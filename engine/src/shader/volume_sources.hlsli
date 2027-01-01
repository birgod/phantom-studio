#ifndef PH_VOLUME_SOURCES_HLSLI
#define PH_VOLUME_SOURCES_HLSLI

// What lets smoke into a PhVolumeSolver's box and has a shape of its own. The
// one that includes this has volume_cells.hlsli and distance_field.hlsli.

struct Source
{
    float4 rows[3]; // from metres round the box's middle to its own frame
    float3 halfSize;
    float shape; // 0 an ellipsoid, 1 a box, 2 where a field is below 0
    float3 color;
    float softness; // of its edge, as a part of its smallest half
    float3 velocity;
    float grip; // how fast the air takes that up, per second
    float smoke; // per second
    float heat;  // per second
    float field; // where that begins (distance_field.hlsli)
    float along; // how fast out of it, on top of the velocity
};

cbuffer Sources : register(b1, space2)
{
    Source sources[16];
};

// How much of a cell of `size` metres at `place` is in a source; `way` is out
// of one that is a field, of length 1, and 0 for others.
float shareOf(Source source, float3 place, float size, out float3 way)
{
    const float4 metres = float4(metresAt(place), 1.0);
    const float3 p = float3(dot(source.rows[0], metres), dot(source.rows[1], metres),
                            dot(source.rows[2], metres));
    const float3 q = abs(p) - source.halfSize;
    const float least = min(source.halfSize.x, min(source.halfSize.y, source.halfSize.z));
    way = 0.0;
    float away;
    if (source.shape > 1.5) {
        const FieldPlace found = fieldAt(source.field, p);
        away = found.away;
        way = normalize(found.way.x * source.rows[0].xyz + found.way.y * source.rows[1].xyz +
                        found.way.z * source.rows[2].xyz);
    } else if (source.shape > 0.5) {
        away = max(q.x, max(q.y, q.z));
    } else {
        away = (length(p / source.halfSize) - 1.0) * least;
    }
    return saturate(0.5 - away / max(source.softness * least, size));
}

float shareOf(Source source, float3 place, float size)
{
    float3 way;
    return shareOf(source, place, size, way);
}

#endif // PH_VOLUME_SOURCES_HLSLI
