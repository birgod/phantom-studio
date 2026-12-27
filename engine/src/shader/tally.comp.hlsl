// Where each of many begins when they are put one after another (PhGpuTally):
// numbers, how many each stands for, or with PH_TALLY_BITS bits, each set one
// standing for one.
//
// By groups of 512 words. With PH_TALLY_COUNT, how many each group comes to;
// with PH_TALLY_SUM, where each group begins, and how many there are in all;
// without either, where each word begins, and of bits, which are set. No
// thread's turn matters to any of it.

static const uint kGroup = 512;
static const uint kEach = kGroup / 64; // words, for each thread

#if defined(PH_TALLY_COUNT)
ByteAddressBuffer words : register(t0, space0);
RWByteAddressBuffer sums : register(u0, space1);
#elif defined(PH_TALLY_SUM)
RWByteAddressBuffer sums : register(u0, space1);
// What a draw or a dispatch takes, then how many there are.
RWByteAddressBuffer arguments : register(u1, space1);
#else
ByteAddressBuffer words : register(t0, space0);
ByteAddressBuffer sums : register(t1, space0);
RWByteAddressBuffer begins : register(u0, space1);
#ifdef PH_TALLY_BITS
RWByteAddressBuffer places : register(u1, space1);
#endif
#endif

cbuffer Params : register(b0, space2)
{
    // x: words; y: groups; z: no more than so many are taken; w: how many
    // indices each is of a draw, or 0 for one group each of a dispatch.
    uint4 counts;
};

groupshared uint held[64];

uint before(uint thread)
{
    uint sum = 0;
    for (uint i = 0; i < thread; ++i)
        sum += held[i];
    return sum;
}

#ifndef PH_TALLY_SUM
uint wordAt(uint i)
{
    return i < counts.x ? words.Load(i * 4) : 0;
}
uint worth(uint word)
{
#ifdef PH_TALLY_BITS
    return countbits(word);
#else
    return word;
#endif
}
#endif

[numthreads(64, 1, 1)]
void main(uint3 group : SV_GroupID, uint thread : SV_GroupIndex)
{
    uint i;
#if defined(PH_TALLY_SUM)
    // 16 groups for each thread: 1024 at most.
    uint own = 0;
    for (i = thread * 16; i < thread * 16 + 16; ++i)
        own += i < counts.y ? sums.Load(i * 4) : 0;
    held[thread] = own;
    GroupMemoryBarrierWithGroupSync();
    uint at = before(thread);
    for (i = thread * 16; i < thread * 16 + 16 && i < counts.y; ++i) {
        const uint of = sums.Load(i * 4);
        sums.Store(i * 4, at);
        at += of;
    }
    if (thread == 63) {
        const uint all = before(63) + own;
        const uint taken = min(all, counts.z);
        if (counts.w > 0) {
            arguments.Store4(0, uint4(taken * counts.w, 1, 0, 0));
            arguments.Store(16, 0);
        } else {
            arguments.Store4(0, uint4(taken, 1, 1, 0));
            arguments.Store(16, 0);
        }
        arguments.Store(20, all);
    }
#else
    const uint first = group.x * kGroup + thread * kEach;
    uint own = 0;
    for (i = 0; i < kEach; ++i)
        own += worth(wordAt(first + i));
    held[thread] = own;
    GroupMemoryBarrierWithGroupSync();
#if defined(PH_TALLY_COUNT)
    if (thread == 63)
        sums.Store(group.x * 4, before(63) + own);
#else
    uint at = sums.Load(group.x * 4) + before(thread);
    for (i = 0; i < kEach && first + i < counts.x; ++i) {
        uint word = wordAt(first + i);
        begins.Store((first + i) * 4, at);
#ifdef PH_TALLY_BITS
        while (word != 0 && at < counts.z) {
            const uint bit = firstbitlow(word);
            word &= word - 1;
            places.Store(at * 4, (first + i) * 32 + bit);
            ++at;
        }
#else
        at += word;
#endif
    }
#endif
#endif
}
