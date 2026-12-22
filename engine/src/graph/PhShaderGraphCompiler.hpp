#pragma once

#include "core/PhProvider.hpp"
#include "reflection/PhApi.hpp"

#include <array>
#include <string>
#include <string_view>
#include <vector>

class PhArchive;

// A value or a texture a shader graph asks each of its users for.
struct PhShaderGraphParameter {
  std::string name;
  // "float", "float2", "float3", "float4", "color" or "texture2d".
  std::string type;
  std::string description;
  // What a user that says nothing has, as many numbers as the type is wide.
  std::array<float, 4> value{};
};

// A compiled shader graph: a fragment shader and what to bind for it.
//
// A surface's (Unlit, Pbr), all of which PhGraphMaterial3dResource binds:
//
//   b0  float4 camera (xyz), time in seconds (w)
//       float4 alpha cutoff (x)
//       int4   a bit per texture: given at all (x), holds linear light (y)
//       float4 per value, in the order of `values`
//   b1  the scene's lights (lighting.hlsli)              -- Pbr only
//   t0  the textures, in the order of `textures`, then   -- Pbr only:
//       irradiance, reflection, shadow atlas, cookie atlas
//
// A layer's (Layer), of which PhGraphMaterial2d and PhShapeRenderer2d bind:
//
//   b0  float4 the layer's size (xy), time in seconds (w)
//       float4 the renderer's tint, the layer's opacity in its alpha
//       float4 where in the picture the layer's UV begins (xy) and how much of
//              it there is across it (zw), negative when flipped
//       int4   a bit per texture: given at all (x), holds linear light (y),
//              is premultiplied (z); whether there is a picture (w)
//       float4 per value, in the order of `values`
//   b1  color2d.hlsli
//   t0  the picture the layer shows, when it is read (usesPicture), then the
//       textures, in the order of `textures`
struct PhShaderGraphProgram {
  enum class Shading { Unlit, Pbr, Layer };

  // Its path without the stage or an extension.
  std::string shader;
  Shading shading = Shading::Pbr;
  // Reads the clock, so what it draws changes though nothing in the scene does.
  bool usesTime = false;
  // Reads the picture of the layer it draws.
  bool usesPicture = false;
  std::vector<PhShaderGraphParameter> values;
  std::vector<PhShaderGraphParameter> textures;

  static constexpr size_t MaxValues = 64;
  // A stage has 16 sampler slots. A Pbr surface's own take four, a layer's
  // picture one.
  static constexpr size_t maxTextures(Shading shading) {
    return shading == Shading::Pbr ? 12 : shading == Shading::Layer ? 15 : 16;
  }
};

// Something wrong with a graph, and at which of its nodes (an id; empty when it
// is the graph as a whole).
struct PhShaderGraphIssue {
  std::string node;
  std::string message;
  bool operator==(const PhShaderGraphIssue &) const = default;
};

// Makes a shader of a shader graph. A plugin brings it, and with it the node
// kinds and the shader compiler, which is why it is one: an exported project
// carries the shaders made here and needs neither (PhShaderGraphResource).
//
// Called on a loading thread, a call at a time per graph but several graphs at
// once.
class PH_API PhShaderGraphCompiler : public PhProvider {
public:
  static constexpr std::string_view kKind = "shaderGraph";

  struct Source {
    // The shader's text, and a name for all that decides what it compiles to.
    // Two graphs that differ only in their layout have the same key.
    std::string code;
    std::string key;
    PhShaderGraphProgram program;
    // Not empty: there is no shader.
    std::vector<PhShaderGraphIssue> issues;
  };

  // Changes when the same graph may come out differently (its headers, its
  // compiler): what was compiled by another is compiled again.
  virtual std::string version() const = 0;
  // `model` as PhGraphModelResource::model() has it, `family` as its
  // graphFamily(). Its nodes are made anew, under ids of their own: the graph
  // may be open.
  virtual Source generate(const PhArchive &model,
                          const std::string &family) const = 0;
  // Compiles for this platform into `path` (its folder exists), whatever the
  // extension. What is wrong, nothing when it was made.
  virtual std::vector<PhShaderGraphIssue>
  compile(const Source &source, const std::string &path) const = 0;
};
