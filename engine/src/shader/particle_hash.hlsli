#ifndef PH_PARTICLE_HASH_HLSLI
#define PH_PARTICLE_HASH_HLSLI

// What a particle draws at random: numbers that follow from its own and the
// seed alone, so it is the same one however it is come to.

// PCG (O'Neill 2014), as a hash (Jarzynski & Olano 2020).
uint pcg(uint v)
{
    const uint state = v * 747796405u + 2891336453u;
    const uint word = ((state >> ((state >> 28) + 4)) ^ state) * 277803737u;
    return (word >> 22) ^ word;
}

struct Random
{
    uint state;
};

Random randomOf(uint number, uint seed, uint stream)
{
    Random random;
    random.state = pcg(number ^ pcg(seed ^ pcg(stream)));
    return random;
}

// 0 up to, never at, 1.
float next(inout Random random)
{
    random.state = pcg(random.state);
    return (random.state >> 8) * (1.0 / 16777216.0);
}

float between(inout Random random, float2 range)
{
    return lerp(range.x, range.y, next(random));
}

#endif // PH_PARTICLE_HASH_HLSLI
