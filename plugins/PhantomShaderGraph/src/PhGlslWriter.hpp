#pragma once

#include <graph/PhShaderGraphCompiler.hpp>

#include <string>
#include <string_view>

// Makes what a layer draws with of a shader in ISF or of Shadertoy
// (PhGlslShader). Each of its passes, the last one too, is a pass of the
// layer's, as large as that, so a pixel of it is one of the shader's however
// the layer lies; what the last came to is then shown as a graph's picture is.
//
// The passes are GLSL for Vulkan; what goes before and after them, the layer's
// picture in and the layer out, is HLSL as PhShaderWriter's.
PhShaderGraphCompiler::Source phGlslSource(const std::string &text,
                                           const std::string &vertex);

// Whether that wrote the code in GLSL.
bool phIsGlsl(std::string_view code);
