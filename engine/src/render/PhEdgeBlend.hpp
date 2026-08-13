#pragma once

// Per-output edge blending for soft-edge projection (multi-projector overlap).
// Each of the 4 edges has a blend width (normalized 0..1 of the presented
// image; 0 = no blend) and a gamma shaping the intensity ramp so two
// overlapping projectors sum to a uniform brightness. Applied at present time,
// in the output's displayed image space (after crop), so one shared canvas can
// feed several differently-blended outputs.
struct PhEdgeBlend {
  float widthL = 0.0f;
  float widthR = 0.0f;
  float widthT = 0.0f;
  float widthB = 0.0f;
  float gammaL = 2.2f;
  float gammaR = 2.2f;
  float gammaT = 2.2f;
  float gammaB = 2.2f;

  bool isIdentity() const {
    return widthL <= 0.0f && widthR <= 0.0f && widthT <= 0.0f && widthB <= 0.0f;
  }
};
