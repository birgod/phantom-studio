#version 450

layout(location = 0) in vec3 nearWorld;
layout(location = 1) in vec3 farWorld;

layout(location = 0) out vec4 fragColor;

// SDL3 GPU: fragment uniforms at set=3
layout(set = 3, binding = 0) uniform FragGridBlock {
    mat4  vp;
    vec4  cameraPos;  // xyz = camera world pos
    float nearFade;
    float farFade;
    vec2  pad;
};

// Anti-aliased grid line factor using Ben Golus method.
// Returns 1.0 on a line, 0.0 elsewhere.
float gridLine(vec2 uv, float scale) {
    vec2 coord = uv / scale;
    vec2 d = fwidth(coord);
    vec2 g = abs(fract(coord - 0.5) - 0.5) / d;
    return 1.0 - min(min(g.x, g.y), 1.0);
}

void main() {
    float dy = farWorld.y - nearWorld.y;
    if (abs(dy) < 1e-6) discard;

    float t = -nearWorld.y / dy;
    if (t <= 0.0 || t > 1.0) discard;

    vec3 hit = nearWorld + t * (farWorld - nearWorld);
    vec2 uv  = hit.xz;

    // Distance-based fade
    float dist = length(hit - cameraPos.xyz);
    float fade = 1.0 - clamp((dist - nearFade) / max(farFade - nearFade, 1.0), 0.0, 1.0);
    if (fade < 0.001) discard;

    // Fine grid (1-unit) and coarse grid (10-unit)
    float fine   = gridLine(uv, 1.0);
    float coarse = gridLine(uv, 10.0);

    // Axis lines: X-axis at world Z=0 (red), Z-axis at world X=0 (blue)
    vec2 du      = fwidth(uv);
    float xAxis  = 1.0 - clamp(abs(uv.y) / (du.y * 1.5), 0.0, 1.0);
    float zAxis  = 1.0 - clamp(abs(uv.x) / (du.x * 1.5), 0.0, 1.0);

    // Compose layers (coarser/brighter wins, axes win over grid)
    vec3  rgb = vec3(0.35);
    float a   = fine * 0.5;

    if (coarse > a) { rgb = vec3(0.55); a = coarse * 0.8; }
    if (xAxis  > a) { rgb = vec3(0.80, 0.25, 0.25); a = xAxis; }
    if (zAxis  > a) { rgb = vec3(0.25, 0.25, 0.80); a = zAxis; }

    a *= fade;
    if (a < 0.001) discard;

    // Write correct depth so opaque objects occlude the grid
    vec4 clip = vp * vec4(hit, 1.0);
    gl_FragDepth = clamp(clip.z / clip.w, 0.0, 1.0);

    fragColor = vec4(rgb, a);
}
