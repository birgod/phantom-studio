#pragma once

#include <graph/PhShaderGraphCompiler.hpp>

#include <string>

// The compute shader around the code someone wrote for one point: it reads the
// point, calls the code with the values it asks for and writes what became of
// the point (shaders/point_code.hlsli). Without a key, which is the compiler's.
PhShaderGraphCompiler::PointSource phPointSource(const std::string &code);
