#pragma once

#include "reflection/PhApi.hpp"

#include <string>
#include <string_view>
#include <vector>

// Which instruction set the SIMD kernels (simd/) run on.
//
// A kernel is compiled for each set in PhSimdTargets.hpp and the best this
// machine has is taken when it is first called. Each has a plain loop beside
// it that says what it must give: a kernel that writes bytes writes the same
// bytes, on every set (no fused multiply-add, no approximations).
//
// PH_SIMD_TARGET names a set to run on instead ("SSE2", "AVX2", ...), or
// "scalar" for the plain loops: what tells a kernel's bug from another.

// "AVX2", "NEON", ..., or "scalar" when the kernels are switched off.
PH_API std::string phSimdTarget();
// The sets compiled in that this machine has, best first, then "scalar".
PH_API std::vector<std::string> phSimdTargets();
// Runs the kernels on `name` (one of phSimdTargets()) alone; "" for the best
// again. For tests and benchmarks. False for a name not on the list.
PH_API bool phSimdUseTarget(std::string_view name);
// Whether the kernels run at all: false is "scalar", and a caller then takes
// its plain loop.
PH_API bool phSimdEnabled();
