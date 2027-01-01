#pragma once

#include "core/PhProvider.hpp"
#include "reflection/PhApi.hpp"

#include <array>
#include <cstddef>
#include <string>
#include <string_view>
#include <vector>

class PhArchive;

// A value or a texture a shader graph asks each of its users for.
struct PhShaderGraphParameter {
  std::string name;
  // "float", "float2", "float3", "float4", "color", "bool" (0 or 1),
  // "texture2d" or kLut.
  std::string type;
  // A colour lookup table (PhColorLutResource): a texture to the shader, laid
  // out as PhColorLut::layout() has it.
  static constexpr const char *kLut = "lut";
  std::string description;
  // What a user that says nothing has, as many numbers as the type is wide.
  std::array<float, 4> value{};

  // The least and the most a "float" is meant to be. Both the same: it does
  // not say.
  float min = 0.0f;
  float max = 0.0f;
  // What a "float" is one of, in the order they are offered in. None: any
  // number.
  struct Choice {
    std::string name;
    float value = 0.0f;
  };
  std::vector<Choice> choices;
};

// What one shader of a graph samples, in the order it is bound in.
struct PhShaderGraphReads {
  bool picture = false;         // the picture the layer shows
  std::vector<size_t> textures; // of PhShaderGraphProgram::textures
  std::vector<size_t> passes;   // of PhShaderGraphProgram::passes
  // Of them too, as they were a frame earlier (PhShaderGraphPass::kept).
  std::vector<size_t> previous;
  std::vector<size_t> histories; // of PhShaderGraphProgram::histories
  // How far what is behind it is (PhSceneDepth). A surface's alone.
  bool depth = false;
  // What that looks like (PhSceneColor). Likewise.
  bool color = false;
  // The light that all surfaces it scatters in get
  // (PhMaterialRenderContext::given). Likewise.
  bool given = false;

  // Of those three, which are of the view.
  size_t behind() const {
    return (depth ? 1 : 0) + (color ? 1 : 0) + (given ? 1 : 0);
  }
  size_t count() const {
    return (picture ? 1 : 0) + textures.size() + passes.size() +
           previous.size() + histories.size() + behind();
  }
  bool operator==(const PhShaderGraphReads &) const = default;
};

// A picture a layer's graph draws before the layer, with a shader over all of
// it, for those after it to read.
struct PhShaderGraphPass {
  std::string shader; // as PhShaderGraphProgram::shader
  PhShaderGraphReads reads;
  // How many times smaller than the layer it is.
  int divisor = 1;
  // Or how large, in pixels: a formula each (PhExpression) of WIDTH and HEIGHT,
  // the layer's own, and of the program's values by their names. Empty: as the
  // divisor has it.
  std::string width;
  std::string height;
  // Four numbers as they are, in 32-bit floats. Otherwise colours, as seen on
  // screen and premultiplied (so that they can be filtered), in 16-bit ones.
  // ⚠️ Neither is linear light, whatever phHoldsLinearLight says of the format.
  bool data = false;
  // Read smaller, too.
  bool mipmaps = false;
  // Read a frame later, by any shader of the graph: one before it, too, or
  // itself.
  bool kept = false;
};

// What a pass drew in the last while, frame after frame, for shaders to read
// any moment of: all of it in one array of textures, bound as one.
struct PhShaderGraphHistory {
  // Of PhShaderGraphProgram::passes; one that is kept.
  size_t pass = 0;
  // How many times smaller than the layer the frames are; the pass may be
  // larger.
  int divisor = 1;
  // How far back it goes, and how many frames there are to be in that time. Of
  // more than those, some are left out, evenly.
  float seconds = 1.0f;
  int frames = 60;
  bool operator==(const PhShaderGraphHistory &) const = default;

  static constexpr int MaxFrames = 240;
  // One is being replaced, and one is older than all that may be asked for.
  static constexpr int MaxLayers = MaxFrames + 2;
  // How many float4 a shader is told of each: the layer that is the newest (x),
  // how many hold a frame (y) and how many there are (z); then how long ago
  // each was, from the newest on, in seconds.
  static constexpr size_t Rows = 1 + (MaxLayers + 3) / 4;
};

// How a surface's graph moves the vertices of the mesh it is on.
struct PhShaderGraphOffset {
  // As PhShaderGraphProgram::shader, of two vertex shaders: this with
  // _instanced and with _placed (surface_vertex.hlsli). Empty: it moves none.
  std::string shader;
  // How many of the program's textures, from the first on, it reads.
  size_t textures = 0;
  // PhShaderGraphProgram::usesTime, of this alone.
  bool usesTime = false;
  // The furthest one goes, in metres.
  float reach = 0.0f;

  explicit operator bool() const { return !shader.empty(); }
  bool operator==(const PhShaderGraphOffset &) const = default;
};

// The holes a surface's graph has in it, by its opacity, for what draws the
// shape of a mesh and not its colours: a light's depth.
struct PhShaderGraphCutout {
  // As PhShaderGraphProgram::shader. Empty: it has none, or they go by who
  // looks, which a light does not know.
  std::string shader;
  // How many of the program's textures, from the first on, it reads.
  size_t textures = 0;
  // PhShaderGraphProgram::usesTime, of this alone.
  bool usesTime = false;

  explicit operator bool() const { return !shader.empty(); }
  bool operator==(const PhShaderGraphCutout &) const = default;
};

// A compiled shader graph: a fragment shader, a solid's two, or a particle
// graph's compute shaders, and what to bind for it.
//
// A surface's (Unlit, Pbr, Custom), all of which PhGraphMaterial3dResource
// binds:
//
//   b0  float4 camera (xyz), time in seconds (w)
//       float4 alpha cutoff (x)
//       int4   a bit per texture: given at all (x), holds linear light (y)
//       float4 per value, in the order of `values`
//       with tellsView alone, ViewRows of them:
//       float4 the way the view looks (xyz); that times a place, and this, is
//              how far along it the place is, in metres (w)
//       float4 where in what is drawn into the view begins (xy) and how large
//              it is (zw), in pixels
//       float4 from the camera to its top left corner, one metre along the way
//              it looks (xyz); 1 without perspective, when it is a place, none
//              along it (w)
//       float4 from there to its top right (xyz); 1 when the depth is there (w)
//       float4 and to its bottom left (xyz); 1 when what is behind it is
//              there to be seen (w)
//       with transmits or scatters alone, SpotRows of them:
//       float4 x3 from the world to x, y and w of the view
//       float4 1 for each that is so: the light that such surfaces get is there
//              (x), the opacity counts (y), light may pass (z), and the three
//              above are known (w)
//   b1  the scene's lights (lighting.hlsli)              -- isLit() only
//   t0  the textures, in the order of `textures`, the depth and the colour of
//       what is behind it and the light it scatters where it reads those, then
//                                                        -- isLit() only:
//       irradiance, reflection, shadow atlas, cookie atlas, the view's
//       occlusion, and the storage buffer of the lights
//
// The vertex shaders of its offset (PhVertexOffset binds them for others) take
// surface_vertex.hlsli's block at b0, the one above at b1, and at t0 the
// textures the offset reads, then the placements.
//
// The fragment shader of its cutout (PhCutoutShader binds it) takes what those
// give, or surface.vert.hlsl (with tellsObject and tellsSecondUv, the variant
// of it that has those among its outputs, as the surface itself), the block
// above at b0 and the textures it reads at t0. It draws nothing where the
// opacity is below the cutoff.
//
// A layer's (Layer), of which PhGraphMaterial2d and PhShapeRenderer2d bind:
//
//   b0  float4 the layer's size (xy), seconds since the frame before (z), time
//              in seconds (w)
//       float4 the renderer's tint, the layer's opacity in its alpha
//       float4 where in the picture the layer's UV begins (xy) and how much of
//              it there is across it (zw), negative when flipped
//       int4   a bit per texture: given at all (x), holds linear light (y),
//              is premultiplied (z); 1 when there is a picture, and 2 when it
//              holds linear light but this shader does not read it (w)
//       float4 per value, in the order of `values`
//       float4 PhShaderGraphHistory::Rows for each history it reads
//       float4 with tellsFrame alone: how large what is drawn into is, in
//              pixels (xy; for the layer itself its own size), the number of
//              the frame (z), 0 when there is none before it, and the seconds
//              since midnight (w)
//       float4 with it too: the year, the month from 1 and the day (xyz)
//   b1  color2d.hlsli
//   t0  what it reads, in the order of PhShaderGraphReads
//
// Its passes (PhGraphPasses) are given the same, but no tint and no opacity.
//
// That of particles (Particles) is the step PhParticleSystem runs, with what
// the graph says in it: four compute shaders, named by ParticleForms.
//
//   b0  particle_step.hlsli's Params, then
//       int4   a bit per texture: given at all (x), holds linear light (y),
//              is premultiplied (z)
//       float4 per value, in the order of `values`
//   t0  the textures, in the order of `textures`, then what the step reads
//
// That of a solid (Solid) has no surface to be on: it is drawn with the back of
// a box as large as the solid may be (surface.vert.hlsl), and goes along each
// pixel's ray until the graph says that something is there. Two fragment
// shaders, named by SolidForms, which both write the depth of what they find.
//
//   b0  as a surface's up to the textures' bits (no alpha cutoff), then
//       float4   where the eye is (xyz); with 1 in w the view has no
//                perspective, and xyz is the way it looks
//       float4   half the box's sides (xyz), in the solid's own space
//       float4   how many steps a ray takes at most (x), how near is there (y),
//                how much of the distance it dares to go at once (z)
//       float4x4 from the world to the solid's space, back, and from the
//                solid's space to the view's clip space
//       float4 per value, in the order of `values`
//   b1  the scene's lights, t0 the textures and what a Pbr surface has after
//       them; the one for depth has b0 and the textures alone, and in b1
//       float4x4 to where it was in the view's clip space before, then float4
//       to how far away it is
//
// And a compute shader, SolidField, that works out how far the corners of a
// grid are from it (PhSolidFieldBaker): the same b0, but for the first corner
// and how far it is to the next (w) in place of the eye, how many there are and
// how much of a metre the smallest unit of the solid's space is (w) in place of
// the steps, and a world that is the solid's space in metres. t0 the textures,
// u0 a float per corner, x first, then y.
struct PhShaderGraphProgram {
  // Custom: the graph says what becomes of each light.
  enum class Shading { Unlit, Pbr, Layer, Particles, Custom, Solid };
  static constexpr bool isLit(Shading shading) {
    return shading == Shading::Pbr || shading == Shading::Custom;
  }
  static constexpr bool isSurface(Shading shading) {
    return shading == Shading::Unlit || isLit(shading);
  }

  // Its path without the stage or an extension.
  std::string shader;
  Shading shading = Shading::Pbr;
  // Reads the clock, or what it drew itself a frame earlier, so what it draws
  // changes though nothing in the scene does.
  bool usesTime = false;
  // Reads the picture of the layer it draws, in one of its shaders.
  bool usesPicture = false;
  // Its shaders are told which frame it is, and when.
  bool tellsFrame = false;
  // Its shader is told where in the picture it is. A surface's alone.
  bool tellsView = false;
  // Its shaders are told where the thing they are on is: the vertex shader is
  // one that gives them the model matrix. A surface's alone.
  bool tellsObject = false;
  // Its shaders take the mesh's second texture coordinates, which are the first
  // of a mesh that has none: the vertex shader is one that gives them. A
  // surface's alone.
  bool tellsSecondUv = false;
  // Light goes through it from behind, or into it and out beside, as with a PBR
  // material (PhMaterial3dResource::replacesWhatIsBehind, scattersLight). At
  // most one of them, and a Pbr surface's alone; it tells the view, too.
  bool transmits = false;
  bool scatters = false;
  // Goes by which way the surface faces, where it is or who looks at it, so it
  // is seen on a thing and not on a flat picture. Of a preview alone
  // (PhShaderGraphCompiler::Preview), and not kept.
  bool readsShape = false;
  // Every shader of it has all of them.
  std::vector<PhShaderGraphParameter> values;
  std::vector<PhShaderGraphParameter> textures;
  // What `shader` itself reads.
  PhShaderGraphReads reads;
  // Drawn before it, each after those it reads. Only a layer's graph has any.
  std::vector<PhShaderGraphPass> passes;
  // Kept of them.
  std::vector<PhShaderGraphHistory> histories;
  PhShaderGraphOffset offset;
  PhShaderGraphCutout cutout;

  // Those of the passes, then its own, then the offset's and the cutout's.
  std::vector<std::string> shaders() const {
    std::vector<std::string> all;
    for (const PhShaderGraphPass &pass : passes)
      all.push_back(pass.shader);
    all.push_back(shader);
    if (offset)
      all.push_back(offset.shader);
    if (cutout)
      all.push_back(cutout.shader);
    return all;
  }

  // One of several shaders made of one text: the end of its name, and the
  // define it is compiled with.
  struct Form {
    const char *name;
    const char *define;
  };
  // The steps for particles born on a shape, a mesh, points and a picture
  // (PhParticleSystem::Source::Kind).
  static constexpr std::array<Form, 4> ParticleForms = {
      {{"", ""},
       {"_mesh", "PH_PARTICLES_FROM_MESH"},
       {"_points", "PH_PARTICLES_FROM_POINTS"},
       {"_texture", "PH_PARTICLES_FROM_TEXTURE"}}};
  // A solid as it is seen, and its depth alone, with how far it moved.
  static constexpr std::array<Form, 2> SolidForms = {
      {{"", ""}, {"_depth", "PH_SOLID_DEPTH"}}};
  static constexpr Form SolidField = {"_field", "PH_SOLID_FIELD"};

  static constexpr size_t MaxValues = 64;
  // A stage has 16 sampler slots. What lights a surface takes five, a layer's
  // picture one, the passes it reads one each, and the picture particles are
  // born on one.
  static constexpr size_t MaxPasses = 32;
  static constexpr size_t MaxHistories = 8;
  // Those one shader reads. ⚠️ SDL's Vulkan driver shows a shader the first
  // 4096 bytes of a uniform block, and no more, without a word.
  static constexpr size_t MaxHistoriesRead = 3;
  // How many float4 tellsFrame adds.
  static constexpr size_t FrameRows = 2;
  // And tellsView.
  static constexpr size_t ViewRows = 5;
  // And transmits or scatters.
  static constexpr size_t SpotRows = 4;
  static_assert(64 + 16 * (MaxValues +
                           MaxHistoriesRead * PhShaderGraphHistory::Rows +
                           FrameRows) <=
                4096);
  static constexpr size_t maxTextures(Shading shading) {
    switch (shading) {
    case Shading::Unlit:
      return 16;
    case Shading::Pbr:
    case Shading::Custom:
    case Shading::Solid:
      return 11;
    case Shading::Layer:
    case Shading::Particles:
      break;
    }
    return 15;
  }
};

// Compiled code of one point (PhPointCode): a compute shader that runs it for
// 64 points a group, and what to bind for it.
//
//   t0  the points that come in (points.hlsli)
//   t1  those of the step before, with usesPrevious alone
//   then with usesNearby, a PhPointGrid of what it goes on from: its points and
//       its places
//   u0  the points it makes
//   b0  uint4  how many points there are (x), the number of the step (y), a bit
//              per value: given at all (z), the grid's placeMask() (w), 0 when
//              there is no grid
//       uint4  how many points came in (x), and in the step before (y)
//       float4 time in seconds (x), seconds since the step before (y), what the
//              grid was built to reach (z)
//       uint4 per value, in the order of `values`: floats by their bits, an int
//              and a bool as they are
struct PhPointProgram {
  struct Value {
    std::string name;
    std::string type; // "float" to "float4", "int" or "bool"
    bool operator==(const Value &) const = default;
  };
  // Its path without the stage or an extension.
  std::string shader;
  std::vector<Value> values;
  // Reads the clock or the step before, so the points change though nothing
  // that comes in does.
  bool goesOn = false;
  bool usesPrevious = false;
  bool usesNearby = false; // looks for the points round a place

  static constexpr size_t MaxValues = 16;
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
// Called on loading threads, several calls at once: of several graphs, and of
// the shaders of one.
class PH_API PhShaderGraphCompiler : public PhProvider {
public:
  static constexpr std::string_view kKind = "shaderGraph";

  struct PassSource {
    std::string code;
    std::string key;
  };
  struct Source {
    // The shader's text, and a name for all that decides what it compiles to.
    // Two graphs that differ only in their layout have the same key.
    std::string code;
    std::string key;
    PhShaderGraphProgram program;
    // Of program.passes.
    std::vector<PassSource> passes;
    // Of program.offset, less what tells its two shaders apart: a first line
    // that defines PH_INSTANCED or PH_PLACED. No code: it moves nothing. Those
    // of a particle graph and of a solid are told apart the same way
    // (ParticleForms, SolidForms, SolidField).
    PassSource offset;
    // Of program.cutout. No code: there is none.
    PassSource cutout;
    // Not empty: there is no shader.
    std::vector<PhShaderGraphIssue> issues;
  };

  enum class Stage { Vertex, Fragment, Compute };

  // What code of one point takes, and the shader it is made into.
  struct PointSource {
    // As Source has them.
    std::string code;
    std::string key;
    PhPointProgram program;
    // Not empty: it cannot be read, and why ("Line 3: ...").
    std::string error;
  };

  static constexpr const char *Preview = "preview";

  // Changes when the same graph may come out differently (its headers, its
  // compiler): what was compiled by another is compiled again.
  virtual std::string version() const = 0;
  // `model` as PhGraphModelResource::model() has it, `family` as its
  // graphFamily(). Its nodes are made anew, under ids of their own: the graph
  // may be open. That of code (PhGlslShaderResource) has none.
  //
  // With a member Preview, the id of an output pin of one of its nodes, it is
  // the shader that shows what is on that pin, whatever the graph ends in. Its
  // own Graph Input, there when it is a part of others, gives what it declares.
  virtual Source generate(const PhArchive &model,
                          const std::string &family) const = 0;
  // `code` as someone wrote it. Reads and does not compile, so it is quick.
  virtual PointSource readPoints(const std::string &code) const = 0;
  // Compiles the text of one shader for this platform into `path` (its folder
  // exists), whatever the extension. What is wrong, nothing when it was made.
  virtual std::vector<PhShaderGraphIssue> compile(const std::string &code,
                                                  const std::string &path,
                                                  Stage stage) const = 0;
};
