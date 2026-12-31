#pragma once

#include "core/PhColor.hpp"
#include "core/PhTextureSampling.hpp"

#include <array>
#include <optional>
#include <string>
#include <vector>

#include <Eigen/Geometry>
#include <pxr/base/gf/vec4f.h>
#include <pxr/base/tf/token.h>
#include <pxr/base/vt/value.h>
#include <pxr/usd/usd/timeCode.h>
#include <pxr/usd/usdShade/shader.h>

// What a network of shaders says, as far as an engine material can be made of
// it: values, and textures each of whose channels is one of a file's, scaled
// and moved.

// Which primvar something is laid out by, and how that is moved first.
struct PhUsdCoordinates {
  pxr::TfToken set;
  Eigen::Affine2f transform = Eigen::Affine2f::Identity();

  bool isAs(const PhUsdCoordinates &other) const {
    return set == other.set && transform.isApprox(other.transform, 1e-5f);
  }
};

struct PhUsdTexture {
  std::string path; // resolved; empty when there is none to read
  // By the channel it puts out: which of the file's that is, and what is done
  // to it.
  std::array<int, 4> from{0, 1, 2, 3};
  pxr::GfVec4f scale{1.0f};
  pxr::GfVec4f bias{0.0f};
  std::optional<pxr::GfVec4f> fallback;
  std::string colorSpace = "auto"; // or "sRGB" or "raw"
  PhTextureWrap wrapU = PhTextureWrap::Repeat;
  PhTextureWrap wrapV = PhTextureWrap::Repeat;
  PhUsdCoordinates uv{pxr::TfToken("st")};

  bool isPlain() const {
    return from == std::array{0, 1, 2, 3} && scale == pxr::GfVec4f(1.0f) &&
           bias == pxr::GfVec4f(0.0f);
  }
  // That channel in place of all of them.
  void take(int channel);
};

// What feeds an input of a shader: one of these, a texture times a primvar, or
// nothing. A single number is in every place of `value`.
struct PhUsdInput {
  std::optional<pxr::GfVec4f> value;
  std::optional<PhUsdTexture> texture;
  pxr::TfToken primvar;
  pxr::GfVec4f tint{1.0f}; // times the primvar

  bool isValue() const { return !texture && primvar.IsEmpty(); }
  float number(float fallback) const { return value ? (*value)[0] : fallback; }
  PhColor color(const PhColor &fallback) const {
    return value ? PhColor((*value)[0], (*value)[1], (*value)[2], 1.0f)
                 : fallback;
  }
};

// A surface, whatever shader says it.
struct PhUsdShaded {
  PhUsdInput color;
  PhUsdInput opacity;
  PhUsdInput metalness;
  PhUsdInput roughness;
  // A plain texture is one of normals; one that is scaled gives [-1, 1].
  PhUsdInput normal;
  PhUsdInput occlusion;
  PhUsdInput emission;
  float luminance = 1.0f; // times the emission
  // Drawn where the opacity is above it, solid; 0: seen through.
  float cutoff = 0.0f;
  bool thin = false;

  float diffuseRoughness = 0.0f;
  float specularWeight = 1.0f;
  PhColor specularColor{1.0f, 1.0f, 1.0f, 1.0f};
  float ior = 1.5f;
  // What it reflects seen head on, where it says that instead of the index.
  std::optional<PhColor> head;
  PhUsdInput coatWeight;
  PhUsdInput coatRoughness;
  PhUsdInput coatNormal; // as `normal`
  float coatIor = 1.5f;
  float coatDarkening = 0.0f;
  PhColor coatColor{1.0f, 1.0f, 1.0f, 1.0f};
  // How far what it mirrors is drawn out, as `stretch` has it, and which way:
  // in turns, `turned` degrees each.
  float coatAnisotropy = 0.0f;
  float coatTurn = 0.0f;
  float filmWeight = 0.0f;
  float filmThickness = 0.5f; // micrometres
  float filmIor = 1.4f;
  // Lengths are the stage's.
  float transmission = 0.0f;
  PhColor transmissionColor{1.0f, 1.0f, 1.0f, 1.0f};
  float transmissionDepth = 0.0f;
  float dispersionScale = 0.0f;
  float dispersionAbbe = 20.0f;
  std::optional<float> thickness;
  float subsurface = 0.0f;
  PhColor subsurfaceColor{0.8f, 0.8f, 0.8f, 1.0f};
  float subsurfaceRadius = 1.0f;
  PhColor subsurfaceRadiusScale{1.0f, 0.5f, 0.25f, 1.0f};
  float scatterAnisotropy = 0.0f;
  // Whether the coat goes by `normal` as what is below it does.
  bool isCoatAsBelow = false;
  PhUsdInput fuzzWeight;
  PhUsdInput fuzzColor;
  PhUsdInput fuzzRoughness;
  // How far highlights are drawn out, as `stretch` has it, and which way: in
  // turns from the texture's right, `turned` degrees each.
  PhUsdInput anisotropy;
  PhUsdInput turn;
  float turned = 360.0f;
  // OpenPBR's own way of saying which: a texture that gives it from -1 to 1
  // along the texture's right and up, before `turn`.
  PhUsdInput tangent;
  enum class Stretch { OpenPbr, StandardSurface, Gltf };
  Stretch stretch = Stretch::OpenPbr;

  // Nodes there was no way to read, by name, for which something else stands.
  std::vector<std::string> unread;
  // What the engine's material has nothing for.
  std::vector<std::string> missing;
};

std::optional<pxr::GfVec4f> phUsdNumbers(const pxr::VtValue &value);
// A name, whether the file has it as a token or as a string.
std::string phUsdText(const pxr::VtValue &value);
// The attribute an input takes its value from, through whatever interfaces and
// node graphs are between; an output when that is another shader's.
pxr::UsdAttribute phUsdSource(const pxr::UsdShadeShader &shader,
                              const char *name);
// Its value, when no shader feeds it.
pxr::VtValue phUsdConstant(const pxr::UsdShadeShader &shader, const char *name,
                           pxr::UsdTimeCode time);
// The shader that feeds it, and what that is.
pxr::UsdShadeShader phUsdFeeding(const pxr::UsdShadeShader &shader,
                                 const char *name, pxr::TfToken *id);

// What a UsdUVTexture puts out there, but for its file.
PhUsdTexture phUsdUvTexture(const pxr::UsdShadeShader &shader,
                            const std::string &output, pxr::UsdTimeCode time);
PhTextureWrap phUsdWrap(const std::string &name);
// Which primvar a texture is laid out by, and how that is moved, from the input
// that says so; false when a part of it was not read.
bool phUsdUv(pxr::UsdShadeShader shader, const char *input,
             pxr::UsdTimeCode time, PhUsdCoordinates &uv);
