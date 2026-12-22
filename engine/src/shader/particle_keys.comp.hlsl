// What puts a system's particles in order from the back (PhGpuSort), a pair
// for each of those alive: how near it is, and its place among them, the
// oldest 0. particles.comp.hlsl says what the buffers hold.

ByteAddressBuffer particles : register(t0, space0);
ByteAddressBuffer overLife : register(t1, space0);
RWByteAddressBuffer pairs : register(u0, space1);

cbuffer KeysBlock : register(b0, space2)
{
    float4x4 model;
    // As particle.vert.hlsl's.
    float4 eye;
    // x: the slot of the oldest; y: slots; z: how many.
    uint4 range;
    // x: seconds since the last step.
    float4 timing;
};

[numthreads(64, 1, 1)]
void main(uint3 id : SV_DispatchThreadID)
{
    const uint place = id.x;
    if (place >= range.z)
        return;
    const uint at = ((range.x + place) % range.y) * 48;
    const float4 positionAge = asfloat(particles.Load4(at));
    const float4 velocityLife = asfloat(particles.Load4(at + 16));
    const float age = positionAge.w + timing.x;
    // The dead after all that is drawn.
    uint key = 0xffffffff;
    if (age < velocityLife.w) {
        const float x = saturate(age / velocityLife.w) * 63.0;
        const uint entry = min((uint)x, 62u);
        const float speed = lerp(asfloat(overLife.Load(entry * 32 + 20)),
                                 asfloat(overLife.Load(entry * 32 + 52)), x - entry);
        const float3 position = positionAge.xyz + velocityLife.xyz * speed * timing.x;
        const float3 world = mul(model, float4(position, 1.0)).xyz;
        // From the camera's place rather than its plane, so the six faces of
        // a panorama agree. Bits of floats from 0 up are in their order;
        // without perspective they may be negative, and then in the opposite.
        const float distance = eye.w > 0.5 ? dot(eye.xyz, world) : length(world - eye.xyz);
        const uint bits = asuint(distance);
        const uint rising = bits & 0x80000000 ? ~bits : bits | 0x80000000;
        key = min(~rising, 0xfffffffe);
    }
    pairs.Store2(place * 8, uint2(key, place));
}
