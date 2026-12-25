#pragma once

#include "scene/3d/PhSceneExporter3d.hpp"

// Writes a 3D scene as a stage: a .usdz with its pictures in it, or a .usd,
// .usda or .usdc with them in a folder beside it.
class PhUsdSceneExporter : public PhSceneExporter3dInterface {
public:
  const char *name() const override { return "USD"; }
  const std::vector<std::string> &extensions() const override;
  PhSceneExport3d write(const PhNode3d &root, const std::string &path) override;
};
