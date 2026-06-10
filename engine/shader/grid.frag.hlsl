cbuffer FragGridBlock : register(b0, space3)
{
    float4x4 vp;
    float4 cameraPos;
    float nearFade;
    float farFade;
    float2 pad;
};

struct Input
{
    float3 nearWorld : TEXCOORD0;
    float3 farWorld : TEXCOORD1;
};

struct Output
{
    float4 color : SV_Target;
    float depth : SV_Depth;
};

// Anti-aliased grid line factor (Ben Golus method). 1.0 on a line, 0.0 elsewhere.
float gridLine(float2 uv, float scale)
{
    float2 coord = uv / scale;
    float2 d = fwidth(coord);
    float2 g = abs(frac(coord - 0.5) - 0.5) / d;
    return 1.0 - min(min(g.x, g.y), 1.0);
}

Output main(Input input)
{
    Output output;
    output.color = (float4)0.0;
    output.depth = 0.0;

    float dy = input.farWorld.y - input.nearWorld.y;
    if (abs(dy) < 1e-6) { discard; return output; }

    float t = -input.nearWorld.y / dy;
    if (t <= 0.0 || t > 1.0) { discard; return output; }

    float3 hit = input.nearWorld + t * (input.farWorld - input.nearWorld);
    float2 uv = hit.xz;

    float dist = length(hit - cameraPos.xyz);
    float fade = 1.0 - clamp((dist - nearFade) / max(farFade - nearFade, 1.0), 0.0, 1.0);
    if (fade < 0.001) { discard; return output; }

    float fine = gridLine(uv, 1.0);
    float coarse = gridLine(uv, 10.0);

    float2 du = fwidth(uv);
    float xAxis = 1.0 - clamp(abs(uv.y) / (du.y * 1.5), 0.0, 1.0);
    float zAxis = 1.0 - clamp(abs(uv.x) / (du.x * 1.5), 0.0, 1.0);

    float3 rgb = (float3)0.35;
    float a = fine * 0.5;

    if (coarse > a) { rgb = (float3)0.55; a = coarse * 0.8; }
    if (xAxis > a) { rgb = float3(0.80, 0.25, 0.25); a = xAxis; }
    if (zAxis > a) { rgb = float3(0.25, 0.25, 0.80); a = zAxis; }

    a *= fade;
    if (a < 0.001) { discard; return output; }

    float4 clip = mul(vp, float4(hit, 1.0));
    output.depth = clamp(clip.z / clip.w, 0.0, 1.0);
    output.color = float4(rgb, a);
    return output;
}
