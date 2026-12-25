#ifndef PH_SHADER_GRAPH_PARTICLE_HLSLI
#define PH_SHADER_GRAPH_PARTICLE_HLSLI

// A graph of particles, after particle_step.hlsli: the generated shader defines
// the phStepBirth and phStepMove that calls. Its colours are as seen on screen,
// as a particle's are.

float phGraphAspect() { return 1.0; }

float3 phGraphToSignal(float3 color) { return color; }
float3 phGraphFromSignal(float3 signal) { return signal; }

#define PH_GRAPH_PARTICLE 1
#include "shader_graph.hlsli"

// One particle, as it is before the graph has its say.
struct PhGraphPoint
{
    float3 position;
    float3 velocity;
    // There is no picture it is on: how far through its life it is, and a
    // random number of its own.
    float2 uv;
    float age;     // 0 to 1
    float seconds; // since its birth
    float lifetime;
    float size;
    float4 color;
    float4 random; // the same all its life
    float number;
    float3 emitter;
};

// The step's: the particles' own clock, so that a moment sought is the same as
// one played to.
static float phGraphNow = 0.0;
float phGraphTime() { return phGraphNow; }

PhGraphPoint phGraphPoint(StepParticle p)
{
    PhGraphPoint at;
    at.position = p.position;
    at.velocity = p.velocity;
    at.age = saturate(p.age / p.life);
    at.seconds = p.age;
    at.lifetime = p.life;
    at.size = p.size;
    at.color = p.color;
    // A stream that nothing in the step draws from.
    Random random = randomOf(p.number, born.w, 8);
    at.random.x = next(random);
    at.random.y = next(random);
    at.random.z = next(random);
    at.random.w = next(random);
    at.uv = float2(at.age, at.random.x);
    // As far as a float counts.
    at.number = (float)(p.number & 0xffffff);
    at.emitter = p.emitter;
    phGraphNow = p.time;
    return at;
}

// What a graph makes of one stays with it, and spreads: a number that is none,
// or endless, leaves it as it was. By its bits: a compiler may take it that
// there are none such.
bool phGraphIsNumber(float x) { return (asuint(x) & 0x7fffffff) < 0x7f800000; }
float phGraphOr(float x, float before)
{
    return phGraphIsNumber(x) ? x : before;
}
float3 phGraphOr(float3 x, float3 before)
{
    return phGraphIsNumber(x.x) && phGraphIsNumber(x.y) && phGraphIsNumber(x.z)
        ? x : before;
}
// Within what a half holds.
float3 phGraphOrColor(float3 x, float3 before)
{
    return clamp(phGraphOr(x, before), 0.0, 65504.0);
}

// Straight, as every texture is but a canvas's.
float4 phGraphData(float4 sampled, int slot)
{
    if (((phTextures.z >> slot) & 1) && sampled.a > 0.0)
        sampled.rgb /= saturate(sampled.a);
    return sampled;
}

float4 phGraphColor(float4 sampled, int slot)
{
    sampled = phGraphData(sampled, slot);
    if ((phTextures.y >> slot) & 1)
        sampled.rgb = pow(max(sampled.rgb, 0.0), 1.0 / 2.2);
    return sampled;
}

#endif // PH_SHADER_GRAPH_PARTICLE_HLSLI
