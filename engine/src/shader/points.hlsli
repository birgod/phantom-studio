// A point of those that stay on the GPU (PhGpuPoints): PhGpuPoint, 80 bytes.

struct Point
{
    float3 position;
    float size; // 0 is one that is not shown
    float4 rotation;
    float4 color; // as authored: a display's signal
    float3 velocity;
    float intensity;
    float4 custom;
};

Point newPoint()
{
    Point p;
    p.position = 0;
    p.size = 1;
    p.rotation = float4(0, 0, 0, 1);
    p.color = 1;
    p.velocity = 0;
    p.intensity = 0;
    p.custom = 0;
    return p;
}

Point loadPoint(ByteAddressBuffer from, uint i)
{
    const uint at = i * 80;
    const float4 positionSize = asfloat(from.Load4(at));
    const float4 velocityIntensity = asfloat(from.Load4(at + 48));
    Point p;
    p.position = positionSize.xyz;
    p.size = positionSize.w;
    p.rotation = asfloat(from.Load4(at + 16));
    p.color = asfloat(from.Load4(at + 32));
    p.velocity = velocityIntensity.xyz;
    p.intensity = velocityIntensity.w;
    p.custom = asfloat(from.Load4(at + 64));
    return p;
}

// By the bits: a compiler may take a float to be finite.
// ⚠️ With the sign shifted out, not the exponent masked: NVIDIA's (Tegra Orin,
// 595.113) knows the mask for a test of a float, and takes the result of
// arithmetic to pass it.
bool isNumber(float3 v)
{
    return all((asuint(v) << 1) < 0xff000000);
}

void storePoint(RWByteAddressBuffer to, uint i, Point p)
{
    const uint at = i * 80;
    // One that is nowhere, or of which anything else is no number, is not shown.
    // ⚠️ All of it is looked at for the time it takes too: what goes through a
    // shader as it is was otherwise read only as it is written, and to read and
    // write by turns took three times as long (GeForce GTX 1080 Ti).
    const bool whole = isNumber(p.position) && isNumber(p.rotation.xyz) &&
                       isNumber(p.color.rgb) && isNumber(p.velocity) &&
                       isNumber(p.custom.xyz);
    to.Store4(at, asuint(float4(whole ? p.position : float3(0, 0, 0),
                                whole ? max(p.size, 0.0) : 0.0)));
    to.Store4(at + 16, asuint(p.rotation));
    to.Store4(at + 32, asuint(p.color));
    to.Store4(at + 48, asuint(float4(p.velocity, p.intensity)));
    to.Store4(at + 64, asuint(p.custom));
}

float3 turnBy(float4 q, float3 v)
{
    const float3 t = 2.0 * cross(q.xyz, v);
    return v + q.w * t + cross(q.xyz, t);
}

// First `b`, then `a`.
float4 turnAfter(float4 a, float4 b)
{
    return float4(a.w * b.xyz + b.w * a.xyz + cross(a.xyz, b.xyz),
                  a.w * b.w - dot(a.xyz, b.xyz));
}

// What turns +Y towards `up`, of length one, by the shortest way.
float4 turnUpTo(float3 up)
{
    // Straight down there is no shortest way.
    if (up.y < -0.9999)
        return float4(1, 0, 0, 0);
    return normalize(float4(up.z, 0, -up.x, 1.0 + up.y));
}
