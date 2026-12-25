#pragma once

#include "core/PhColor.hpp"

#include <filesystem>
#include <map>
#include <memory>
#include <string>
#include <utility>

#include <pxr/usd/sdf/path.h>
#include <pxr/usd/usd/stage.h>
#include <pxr/usd/usdShade/material.h>

class PhMaterial3dResource;
class PhTextureResource;

// Writes the engine's materials into a stage, each once, as the
// UsdPreviewSurface every program reads, and their pictures beside it. What
// that has no place for is said with MaterialX as well.
class PhUsdMaterialWriter {
public:
  // `pictures` is the folder they go into, made with the first; `from` is what
  // the stage calls it.
  PhUsdMaterialWriter(pxr::UsdStageRefPtr stage, pxr::SdfPath scope,
                      std::filesystem::path pictures, std::string from,
                      std::map<std::string, int> &leftOut);

  // Invalid for none. With `colored` its colour is what its mesh has for
  // displayColor, which is to have tintOf() in it.
  pxr::UsdShadeMaterial write(const std::shared_ptr<PhMaterial3dResource> &from,
                              bool colored);
  static PhColor tintOf(const PhMaterial3dResource *material);
  // Whether a picture is its colour, which leaves a mesh's own none.
  static bool hasColorMap(const PhMaterial3dResource *material);

private:
  struct Look;
  static Look lookOf(const PhMaterial3dResource &material);
  // The stage's name of the picture's file; empty when it has no pixels here.
  std::string fileOf(const std::shared_ptr<PhTextureResource> &texture);

  pxr::UsdStageRefPtr _stage;
  pxr::SdfPath _scope;
  std::filesystem::path _pictures;
  std::string _from;
  std::map<std::string, int> &_leftOut;
  std::map<std::pair<std::shared_ptr<PhMaterial3dResource>, bool>,
           pxr::UsdShadeMaterial>
      _made;
  std::map<std::shared_ptr<PhTextureResource>, std::string> _files;
};
