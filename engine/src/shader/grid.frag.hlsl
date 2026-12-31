cbuffer FragGridBlock : register(b0, space3)
{
    float4x4 invVP;    // inverse view-projection, camera at the origin
    float4x4 vpRel;    // and its forward, for the depth written back
    float4 cameraPos;
    float nearFade;
    float farFade;
    float planeMode;   // 0 = XZ, 1 = XY, 2 = YZ
    float axisAligned; // 1 in an axis-locked ortho view, else 0
    float originDepth; // NDC depth at which the ray origin is taken
    float tMin;        // ray parameter at the start of the depth range
    float pixelRatio;  // of the picture's pixels to one of the view's
    float pad0;
    // The two world axes lying in the grid plane, already projected: a 3D line
    // projects to a 2D line, so dot(xyz, float3(ndc, 1)) is the distance to it
    // in pixels. w is 0 for an axis that does not project to a line at all.
    float4 axisLineU;
    float4 axisLineV;
};

struct Input
{
    float2 ndc : TEXCOORD0;
};

struct Output
{
    float4 color : SV_Target;
    float depth : SV_Depth;
};

// Anti-aliased grid line factor. 1.0 on a line, 0.0 elsewhere.
//
// uvDeriv must be measured before applying the discrete LOD scale. Computing
// fwidth(uv / scale) here is invalid at a decade boundary because neighbouring
// fragments can select scales that differ by 10x, turning the LOD seam into
// spurious dots on GPUs such as V3DV.
float gridLine(float2 uv, float2 uvDeriv, float scale)
{
    float2 coord = uv / scale;
    float2 d = max(uvDeriv / scale, (float2)1e-8);
    float2 g = abs(frac(coord - 0.5) - 0.5) / d;
    return 1.0 - min(min(g.x, g.y), 1.0);
}

Output main(Input input)
{
    Output output;
    output.color = (float4)0.0;
    output.depth = 0.0;

    // Plane normal for the selected grid plane.
    float3 nrm = float3(0.0, 1.0, 0.0);
    if (planeMode > 1.5) nrm = float3(1.0, 0.0, 0.0);      // YZ
    else if (planeMode > 0.5) nrm = float3(0.0, 0.0, 1.0); // XY

    // Camera-relative, so nothing here is bigger than what is on screen except
    // the far end of the ray itself -- and that is rebuilt right where it is
    // used, never carried across the triangle.
    //
    // originDepth puts the ray origin where it passes closest to the camera:
    // the near plane in a perspective view, the camera's own plane in an
    // orthographic one, whose depth range is symmetric and so starts a far
    // plane behind.
    float4 near = mul(invVP, float4(input.ndc, originDepth, 1.0));
    float4 far = mul(invVP, float4(input.ndc, 1.0, 1.0));
    float3 rayOrigin = near.xyz / near.w;
    float3 dir = far.xyz / far.w - rayOrigin;
    float denom = dot(dir, nrm);
    if (abs(denom) < 1e-6) { discard; return output; }

    // The grid plane passes through the world origin, so camera-relative it
    // sits at -dot(cameraPos, nrm).
    float t = (-dot(cameraPos.xyz, nrm) - dot(rayOrigin, nrm)) / denom;
    if (t < tMin || t > 1.0) { discard; return output; }

    // Only the offset from the camera is reconstructed; the world position is
    // that offset plus the exact camera position, never a difference of two
    // far-plane-sized numbers.
    float3 hitRel = rayOrigin + t * dir;
    float3 hit = hitRel + cameraPos.xyz;

    // In-plane coordinates and the colors of the two world axes lying in it.
    // colU tints the line at uv.y==0 (runs along uv.x); colV the line at uv.x==0.
    float2 uv;
    float3 colU, colV;
    if (planeMode > 1.5) {        // YZ plane
        uv = float2(hit.z, hit.y);
        colU = float3(0.25, 0.25, 0.80); // Z axis
        colV = float3(0.25, 0.80, 0.25); // Y axis
    } else if (planeMode > 0.5) { // XY plane
        uv = hit.xy;
        colU = float3(0.80, 0.25, 0.25); // X axis
        colV = float3(0.25, 0.80, 0.25); // Y axis
    } else {                      // XZ ground plane
        uv = hit.xz;
        colU = float3(0.80, 0.25, 0.25); // X axis
        colV = float3(0.25, 0.25, 0.80); // Z axis
    }

    float dist = length(hitRel);
    float fade = 1.0 - clamp((dist - nearFade) / max(farFade - nearFade, 1.0), 0.0, 1.0);
    if (fade < 0.001) { discard; return output; }

    // Over one pixel of the view, which the widths and spacings are in.
    float2 du = fwidth(uv) * pixelRatio;

    // Adaptive grid: two crossfading decades. The finer decade fades out as its
    // lines densify past a comfortable on-screen spacing; because every coarse
    // line is also a line of the next decade, that line keeps the same
    // brightness as the fade advances, so there is no pop or brightness jump at
    // the decade boundary. smoothstep gives zero fade-rate at both ends, so the
    // transition is C1-continuous across zoom.
    float pixelWorld = max(max(du.x, du.y), 1e-8);
    // Axis-locked ortho views want a fine grid to read measurements off; free /
    // perspective views want a coarse one so the near ground stays legible and
    // the scale reads at a glance. targetPx is the min on-screen spacing of the
    // finest lines, so a larger value means fewer, coarser lines.
    float targetPx = (axisAligned > 0.5) ? 15.0 : 45.0;
    float lod = log10(pixelWorld * targetPx);
    float f = frac(lod);
    float sFine = pow(10.0, floor(lod));
    float sCoarse = sFine * 10.0;

    // Within one lattice spacing of the horizon the plane stops resolving: a
    // single pixel spans an unbounded range of it, so the LOD asks for a
    // lattice far coarser than anything else on screen, and the few lines of
    // that lattice sweep across the band as the camera turns. There is nothing
    // to read there, and it flickers. Fade out over that band instead --
    // dist / pixelWorld is the distance to the horizon in pixels, so the fade
    // holds at any zoom.
    fade *= smoothstep(0.0, targetPx, dist / pixelWorld);
    if (fade < 0.001) { discard; return output; }

    float fineFade = 1.0 - smoothstep(0.0, 1.0, f);
    // Uniform brightness for both decades: a coarse line becomes the next
    // decade's fine line with the same brightness, so nothing pops. (Per-role
    // emphasis would jump at the boundary and is intentionally avoided.)
    float g = max(gridLine(uv, du, sCoarse),
                  gridLine(uv, du, sFine) * fineFade);

    // Distance to the axis measured on screen, not by dividing the world
    // coordinate by its screen derivative. That division is a linearisation, and
    // at a grazing angle the ground plane is anything but linear: one pixel from
    // the horizon spans thousands of world units, so every fragment along the
    // whole horizon read as "within 1.5 px of the axis" and the horizon came out
    // painted in the axis colours.
    float3 at = float3(input.ndc, 1.0);
    float axisU = 1.0 - clamp(abs(dot(axisLineU.xyz, at)) / 1.5, 0.0, 1.0);
    float axisV = 1.0 - clamp(abs(dot(axisLineV.xyz, at)) / 1.5, 0.0, 1.0);
    axisU *= axisLineU.w;
    axisV *= axisLineV.w;

    float3 rgb = (float3)0.5;
    float a = g * 0.42;

    if (axisU > a) { rgb = colU; a = axisU; }
    if (axisV > a) { rgb = colV; a = axisV; }

    a *= fade;
    if (a < 0.001) { discard; return output; }

    float4 clip = mul(vpRel, float4(hitRel, 1.0));
    output.depth = clamp(clip.z / clip.w, 0.0, 1.0);
    output.color = float4(rgb, a);
    return output;
}
