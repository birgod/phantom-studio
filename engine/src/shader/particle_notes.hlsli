#ifndef PH_PARTICLE_NOTES_HLSLI
#define PH_PARTICLE_NOTES_HLSLI

// What became of a particle in a step, in 32 bits: whether it died, whether it
// hit something, and the way out of that, on an octahedron, 15 bits each.

static const uint kNoteDied = 1;
static const uint kNoteHit = 2;

// `normal`: 0 where it hit nothing.
uint noteOf(bool died, float3 normal)
{
    uint note = died ? kNoteDied : 0;
    const float much = abs(normal.x) + abs(normal.y) + abs(normal.z);
    if (much <= 0.0)
        return note;
    float2 flat = normal.xy / much;
    if (normal.z < 0.0)
        flat = (1.0 - abs(flat.yx)) * float2(flat.x < 0.0 ? -1 : 1, flat.y < 0.0 ? -1 : 1);
    const uint2 bits = (uint2)round(saturate(flat * 0.5 + 0.5) * 32767.0);
    return note | kNoteHit | (bits.x << 2) | (bits.y << 17);
}

float3 normalOfNote(uint note)
{
    const float2 flat = float2((note >> 2) & 32767, note >> 17) / 32767.0 * 2.0 - 1.0;
    float3 normal = float3(flat, 1.0 - abs(flat.x) - abs(flat.y));
    if (normal.z < 0.0)
        normal.xy = (1.0 - abs(normal.yx))
            * float2(normal.x < 0.0 ? -1 : 1, normal.y < 0.0 ? -1 : 1);
    return normalize(normal);
}

#endif // PH_PARTICLE_NOTES_HLSLI
