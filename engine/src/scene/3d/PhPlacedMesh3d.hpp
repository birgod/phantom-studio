#pragma once

#include "math/PhMatrix.hpp"

#include <cstdint>

class PhMesh3dResource;
class PhSurfaceMaterial3dResource;

// What a PhMeshRendererComponent3d draws, and where: what it would have to look
// for on its node and the ones above. Good for the picture it was asked for.
struct PhPlacedMesh3d {
  PhMesh3dResource *mesh = nullptr; // null: not known
  // The one it is drawn with; null where that is several, or of another kind.
  PhSurfaceMaterial3dResource *material = nullptr;
  uint32_t layers = 0; // PhNode3d::shownLayers
  // Every point of it is drawn where the mesh has it.
  bool staysOnMesh = false;
  PhMatrix4f world = PhMatrix4f::Identity();
  float shadowStrength = 1.0f; // PhFrameLighting::shadowStrength
};
