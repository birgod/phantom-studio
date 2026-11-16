#pragma once

// The instruction sets the SIMD kernels are compiled for, said before any
// Highway header (every kernel source includes this first): x86-64 SSE2 (the
// baseline), SSE4 and AVX2; arm64 NEON. AVX-512 is many more copies of each
// kernel for few machines, and the arm64 machines this runs on (Raspberry Pi
// 5, Jetson Orin, Apple's) have no SVE. See polish/design-simd.md.
#ifndef HWY_DISABLED_TARGETS
#define HWY_DISABLED_TARGETS                                                   \
  (HWY_AVX10_2 | HWY_AVX3_SPR | HWY_AVX3_ZEN4 | HWY_AVX3_DL | HWY_AVX3 |       \
   HWY_SSSE3 | HWY_SVE2_128 | HWY_SVE_256 | HWY_SVE2 | HWY_SVE |               \
   HWY_NEON_BF16)
#endif
