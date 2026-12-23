// What the particles near one do to it (PhParticleSettings::repulsion and the
// rest), as they were at the step's start: they are in a grid of their own
// (PhPointGrid), so that none is read while another thread moves it on.

struct Flock
{
    float3 push; // away from each, the more the nearer it is
    float3 pull; // to the middle of them, 1 at the reach
    float3 pace; // their mean velocity
    bool any;
};

// Of the particle `number`, counted from the oldest alive as the grid does.
Flock flockAt(float3 position, uint number, float reach, uint mask, uint seed)
{
    Flock flock;
    flock.push = 0;
    flock.pull = 0;
    flock.pace = 0;
    float count = 0.0;
    const int3 middle = cubeOf(position, reach);
    for (uint which = 0; which < 27; ++which) {
        const Cube cube = cubeRound(middle, which, mask);
        for (uint i = 0; i < cube.count; ++i) {
            Neighbour other;
            uint at;
            if (!neighbourIn(cube, i, reach, other, at) || other.number == number)
                continue;
            const float3 away = position - other.position;
            const float apart = length(away);
            if (apart >= reach)
                continue;
            float3 way;
            if (apart > 1e-6 * reach) {
                way = away / apart;
            } else {
                // In one place, each takes a way of its own.
                Random random = randomOf(number, seed, 2);
                const float z = next(random) * 2.0 - 1.0;
                const float turn = next(random) * 6.2831853;
                way = float3(sqrt(1.0 - z * z) * float2(cos(turn), sin(turn)), z);
            }
            flock.push += way * ((1.0 - apart / reach) * cube.each);
            flock.pull -= away * cube.each;
            flock.pace += velocityOfNeighbour(at) * cube.each;
            count += cube.each;
        }
    }
    flock.any = count > 0.0;
    if (flock.any) {
        flock.pull /= count * reach;
        flock.pace /= count;
    }
    return flock;
}
