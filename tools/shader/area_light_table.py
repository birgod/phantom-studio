#!/usr/bin/env python3
"""Works out engine/src/shader/area_light_table.hlsli.

What a surface of some roughness sends to the eye of a light with an area is an
integral over that area. It has a closed form for a cosine lobe, and for one
that a matrix has turned, stretched and leant over ("Real-Time Polygonal-Light
Shading with Linearly Transformed Cosines", Heitz, Dupuy, Hill and Neubelt,
2016). This finds the matrix that makes such a lobe most like the engine's own
(GGX with the height-correlated Smith term, brdf.hlsli), for a few roughnesses
and angles between which the shader interpolates.

The matrix is R(angle) * [[m11, 0, m13], [0, m22, 0], [0, 0, 1]], where R leans
Z over in the plane of the normal and the eye. The table has the m by the
square of the roughness, for so they hardly change where that is small and a
small table does. What all of the lobe sends, which is its size, goes into a
second table: for a reflectance F0, F0 * x + y (Schlick).

    python3 tools/shader/area_light_table.py     # needs numpy and scipy
"""

import pathlib

import numpy as np
from scipy.optimize import minimize

ROUGHNESSES = 12
ANGLES = 16
LEAST = 0.03  # as pbr_surface.hlsli has it
LOWEST = 0.02  # the cosine to the eye from which on it stays the same
SAMPLES = 40

OUT = (
    pathlib.Path(__file__).resolve().parents[2]
    / "engine/src/shader/area_light_table.hlsli"
)

_u = (np.arange(SAMPLES) + 0.5) / SAMPLES
U1, U2 = (a.ravel() for a in np.meshgrid(_u, _u))


def eye(cosine):
    return np.array([np.sqrt(max(1.0 - cosine * cosine, 0.0)), 0.0, cosine])


def brdf(view, light, alpha):
    """D * Vis * NdotL and the density of `sample_brdf`; light is (n, 3)."""
    half = view + light
    half /= np.maximum(np.linalg.norm(half, axis=1, keepdims=True), 1e-12)
    nl, nv, nh = light[:, 2], view[2], half[:, 2]
    a2 = alpha * alpha
    d = a2 / (np.pi * ((nh * nh) * (a2 - 1.0) + 1.0) ** 2)
    up = np.maximum(nl, 0.0)
    vis = 0.5 / np.maximum(
        up * np.sqrt(nv * nv * (1 - a2) + a2) + nv * np.sqrt(up * up * (1 - a2) + a2),
        1e-12,
    )
    value = np.where(nl > 0.0, d * vis * up, 0.0)
    return value, d * nh / np.maximum(4.0 * (half @ view), 1e-12)


def sample_brdf(view, alpha):
    phi = 2.0 * np.pi * U1
    cosine = np.sqrt((1.0 - U2) / (1.0 + (alpha * alpha - 1.0) * U2))
    sine = np.sqrt(np.maximum(1.0 - cosine * cosine, 0.0))
    half = np.stack([sine * np.cos(phi), sine * np.sin(phi), cosine], 1)
    return 2.0 * (half @ view)[:, None] * half - view


def matrix(m11, m22, m13, angle):
    c, s = np.cos(angle), np.sin(angle)
    lean = np.array([[c, 0.0, s], [0.0, 1.0, 0.0], [-s, 0.0, c]])
    return lean @ np.array([[m11, 0.0, m13], [0.0, m22, 0.0], [0.0, 0.0, 1.0]])


def lobe(inverse, light):
    there = light @ inverse.T
    length = np.linalg.norm(there, axis=1)
    return (
        np.maximum(there[:, 2] / length, 0.0)
        / np.pi
        * abs(np.linalg.det(inverse))
        / length**3
    )


def fit(cosine, alpha, start):
    view = eye(cosine)
    lights = sample_brdf(view, alpha)
    value, density = brdf(view, lights, alpha)
    share = value / np.maximum(density, 1e-12)
    norm = share.mean()
    half = view + lights
    half /= np.linalg.norm(half, axis=1, keepdims=True)
    rise = np.mean(share * (1.0 - np.clip(half @ view, 0.0, 1.0)) ** 5)
    middle = (share[:, None] * lights).mean(0)
    angle = np.arctan2(middle[0], middle[2]) if cosine < 1.0 else 0.0

    phi = 2.0 * np.pi * U1
    r = np.sqrt(U2)
    cosines = np.stack([r * np.cos(phi), r * np.sin(phi), np.sqrt(1.0 - U2)], 1)

    def off(m):
        m11, m22, m13 = m if cosine < 1.0 else (m[0], m[0], 0.0)
        if min(m11, m22) < 1e-6:
            return 1e9
        forward = matrix(m11, m22, m13, angle)
        inverse = np.linalg.inv(forward)
        own = cosines @ forward.T
        own /= np.linalg.norm(own, axis=1, keepdims=True)
        total = 0.0
        for way in (lights, own):
            one, one_density = brdf(view, way, alpha)
            other = lobe(inverse, way)
            total += np.mean(
                np.abs(one / norm - other) ** 3 / np.maximum(one_density + other, 1e-9)
            )
        # In units of the lobe's own height, which grows without end.
        return total * alpha**4

    start = np.asarray(start) if cosine < 1.0 else np.asarray(start[:1])
    size = np.vstack([start] + [start + e for e in np.eye(len(start)) * alpha * 0.1])
    best = minimize(
        off,
        start,
        method="Nelder-Mead",
        options={"initial_simplex": size, "xatol": alpha * 1e-4, "fatol": 1e-12,
                 "maxiter": 400},
    ).x
    if cosine >= 1.0:
        best = np.array([best[0], best[0], 0.0])
    return best, angle, (norm - rise, rise)


def cosine_at(j):
    return np.cos(np.arccos(LOWEST) * j / (ANGLES - 1))


def work_out():
    table = np.zeros((ROUGHNESSES, ANGLES, 4))
    sizes = np.zeros((ROUGHNESSES, ANGLES, 2))
    for i in range(ROUGHNESSES):
        roughness = LEAST + (1.0 - LEAST) * i / (ROUGHNESSES - 1)
        alpha = roughness * roughness
        start = np.array([alpha, alpha, 0.0])
        for j in range(ANGLES):
            start, angle, sizes[i, j] = fit(cosine_at(j), alpha, start)
            table[i, j] = [*(start / alpha), angle + np.arccos(cosine_at(j))]
    return table, sizes


def rows(table, across):
    kind = f"float{table.shape[2]}"
    return ",\n".join(
        "    " + ", ".join(f"{kind}({', '.join(f'{v:.5g}' for v in cell)})" for cell in part)
        for row in table
        for part in np.array_split(row, ANGLES // across)
    )


def main():
    table, sizes = work_out()
    OUT.write_text(
        f"""#ifndef PH_AREA_LIGHT_TABLE_HLSLI
#define PH_AREA_LIGHT_TABLE_HLSLI

// Made by tools/shader/area_light_table.py, which says what it is.

#define PH_AREA_ROUGHNESSES {ROUGHNESSES}
#define PH_AREA_ANGLES {ANGLES}
#define PH_AREA_LEAST_ROUGHNESS {LEAST}
#define PH_AREA_LOWEST_COSINE {LOWEST}

// By roughness, then by the angle to the eye: m11, m22 and m13 over the square
// of the roughness, and how far it leans back from where a mirror would send it.
static const float4 kAreaLobes[PH_AREA_ROUGHNESSES * PH_AREA_ANGLES] = {{
{rows(table, 2)}
}};

// How much of the light from all round it sends to the eye: F0 * x + y.
static const float2 kAreaSizes[PH_AREA_ROUGHNESSES * PH_AREA_ANGLES] = {{
{rows(sizes, 4)}
}};

#endif // PH_AREA_LIGHT_TABLE_HLSLI
"""
    )


if __name__ == "__main__":
    main()
