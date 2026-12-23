// Keys for PhGpuSort that put what is far from the eye first.

// `eye` as PhSight writes it: xyz where a view looks from; w above 0.5: the way
// it looks, without perspective. Below 0xffffffff, which is left for what is
// not drawn at all.
uint orderFromBack(float4 eye, float3 world)
{
    // From the camera's place rather than its plane, so the six faces of
    // a panorama agree. Bits of floats from 0 up are in their order;
    // without perspective they may be negative, and then in the opposite.
    const float distance = eye.w > 0.5 ? dot(eye.xyz, world) : length(world - eye.xyz);
    const uint bits = asuint(distance);
    const uint rising = bits & 0x80000000 ? ~bits : bits | 0x80000000;
    return min(~rising, 0xfffffffe);
}
