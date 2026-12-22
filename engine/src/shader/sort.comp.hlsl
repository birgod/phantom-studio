// Pairs of a key and a value in ascending order (PhGpuSort): the bitonic
// network (Batcher 1968) whose every exchange leaves the smaller in front, so
// that what is missing past the end of a count that is no power of two is as
// good as the largest, and is never moved.
//
// Two sorted halves become one by a fold -- the first with the last, the
// second with the last but one, ... -- and then halvings: each half's elements
// with the other's, in ever smaller blocks. What fits in shared memory is done
// there.

RWByteAddressBuffer pairs : register(u0, space1);

cbuffer SortBlock : register(b0, space2)
{
    uint count;
    uint block; // FOLD, HALVE: how many are folded or halved, a power of two
    uint2 unused;
};

// PhGpuSort.cpp has them too.
#define THREADS 256
#define HELD 512

// By the value too: two equal keys come out in one order every time.
bool isAfter(uint2 a, uint2 b)
{
    return a.x > b.x || (a.x == b.x && a.y > b.y);
}

#if defined(PH_SORT_FOLD) || defined(PH_SORT_HALVE)

[numthreads(THREADS, 1, 1)]
void main(uint3 id : SV_DispatchThreadID)
{
    const uint halfway = block / 2;
    const uint begin = id.x / halfway * block;
    const uint within = id.x % halfway;
    const uint a = begin + within;
#ifdef PH_SORT_FOLD
    const uint b = begin + block - 1 - within;
#else
    const uint b = a + halfway;
#endif
    if (b >= count)
        return;
    const uint2 first = pairs.Load2(a * 8);
    const uint2 second = pairs.Load2(b * 8);
    if (isAfter(first, second)) {
        pairs.Store2(a * 8, second);
        pairs.Store2(b * 8, first);
    }
}

#else

groupshared uint2 held[HELD];

void exchange(uint a, uint b)
{
    const uint2 first = held[a];
    const uint2 second = held[b];
    if (isAfter(first, second)) {
        held[a] = second;
        held[b] = first;
    }
}

[numthreads(THREADS, 1, 1)]
void main(uint3 group : SV_GroupID, uint thread : SV_GroupIndex)
{
    const uint begin = group.x * HELD;
    uint i;
    for (i = thread * 2; i < thread * 2 + 2; ++i)
        held[i] = begin + i < count ? pairs.Load2((begin + i) * 8) : 0xffffffff;
    GroupMemoryBarrierWithGroupSync();

#ifdef PH_SORT_BLOCKS
    for (uint sorted = 2; sorted <= HELD; sorted *= 2) {
        const uint fold = thread / (sorted / 2) * sorted;
        const uint within = thread % (sorted / 2);
        exchange(fold + within, fold + sorted - 1 - within);
        GroupMemoryBarrierWithGroupSync();
        for (uint size = sorted / 2; size > 1; size /= 2) {
            const uint a = thread / (size / 2) * size + thread % (size / 2);
            exchange(a, a + size / 2);
            GroupMemoryBarrierWithGroupSync();
        }
    }
#else // PH_SORT_FINISH
    for (uint size = HELD; size > 1; size /= 2) {
        const uint a = thread / (size / 2) * size + thread % (size / 2);
        exchange(a, a + size / 2);
        GroupMemoryBarrierWithGroupSync();
    }
#endif

    for (i = thread * 2; i < thread * 2 + 2; ++i)
        if (begin + i < count)
            pairs.Store2((begin + i) * 8, held[i]);
}

#endif
