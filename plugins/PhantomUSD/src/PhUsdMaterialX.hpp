#pragma once

#include "PhUsdShading.hpp"

#include <functional>
#include <optional>
#include <string>
#include <utility>
#include <vector>

#include <pxr/usd/usd/timeCode.h>
#include <pxr/usd/usdShade/shader.h>

// Reads a surface said with MaterialX's nodes, the way USD holds them: as
// shaders named by their definitions ("ND_open_pbr_surface_surfaceshader").
// Needs nothing of MaterialX itself, and so reads no .mtlx file.
class PhUsdMaterialX {
public:
  // The path of the picture a node's `file` names; empty for none to read.
  using FileOf = std::function<std::string(const pxr::UsdShadeShader &)>;

  PhUsdMaterialX(pxr::UsdTimeCode time, FileOf fileOf)
      : _time(time), _fileOf(std::move(fileOf)) {}

  // Nothing for a shader that is no surface of MaterialX's it knows.
  std::optional<PhUsdShaded> read(const pxr::UsdShadeShader &shader);

private:
  PhUsdInput input(const pxr::UsdShadeShader &shader, const char *name,
                   const pxr::GfVec4f &fallback, int depth = 0);
  // What a node puts out, before it is looked at whether that is anything.
  PhUsdInput node(const pxr::UsdShadeShader &shader, const std::string &id,
                  const std::string &output, int depth);
  PhUsdInput image(const pxr::UsdShadeShader &shader, const std::string &kind,
                   const std::string &id, const std::string &output, int depth);
  // For what can only be a number here.
  float number(const pxr::UsdShadeShader &shader, const char *name,
               float fallback);
  PhColor color(const pxr::UsdShadeShader &shader, const char *name,
                const PhColor &fallback);

  // An OpenPBR surface's opacity, fuzz and tangent, each of which can be said
  // by several nodes that are one thing here.
  void setOpacity(const pxr::UsdShadeShader &shader, PhUsdShaded &made);
  bool setBrightestFuzz(const pxr::UsdShadeShader &shader, PhUsdShaded &made);
  void setTangent(const pxr::UsdShadeShader &shader, PhUsdShaded &made,
                  const char *name = "geometry_tangent");
  void setCoatTangent(const pxr::UsdShadeShader &shader, PhUsdShaded &made);
  // Of a surface whose colour and thickness are known already.
  void setSubsurfaceColor(const pxr::UsdShadeShader &shader, PhUsdShaded &made);

  PhUsdInput times(PhUsdInput a, PhUsdInput b);
  PhUsdInput plus(PhUsdInput a, PhUsdInput b);
  PhUsdInput combined(const std::vector<PhUsdInput> &parts);
  // The nodes named in the last read that something else stands for.
  void lose(const std::string &what);

  pxr::UsdTimeCode _time;
  FileOf _fileOf;
  std::vector<std::string> _unread;
  std::vector<std::string> _missing;
};
