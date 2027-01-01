#pragma once

#include <scene/3d/PhSceneExporter3d.hpp>

// Writes the smoke of a 3D scene as it stands: a .vdb for each Volume Field,
// where it is in the scene, in metres and with Y up. One that a Simulation
// Cache plays back is written as numbered files, all that was recorded.
class PhOpenVdbSceneExporter : public PhSceneExporter3dInterface {
public:
  const char *name() const override { return "OpenVDB"; }
  const std::vector<std::string> &extensions() const override;
  PhSceneExport3d write(const PhNode3d &root, const std::string &path) override;
};
