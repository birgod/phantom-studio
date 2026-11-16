#pragma once

#include "reflection/PhApi.hpp"
#include "resource/3d/PhMesh3dResource.hpp"

#include <memory>

class PhMesh3d;

// Base for parametric primitive meshes (Godot PrimitiveMesh style). A subclass
// exposes shape parameters as reflected properties and implements
// buildGeometry; the base regenerates the CPU geometry on load and after any
// parameter edit, so only the parameters are serialized (never the derived
// vertices). Since it is a PhMesh3dResource, a PhMeshComponent3d references and
// renders it unchanged.
class PH_API PhPrimitiveMesh3dResource : public PhMesh3dResource {
public:
  PhPrimitiveMesh3dResource() = default;

protected:
  // Build the CPU geometry from the current parameters (GPU-free).
  virtual std::shared_ptr<PhMesh3d> buildGeometry() const = 0;

  // Rebuild geometry into the base mesh slot. Call from parameter setters; the
  // base setMesh marks the resource dirty so GPU buffers re-prepare.
  void regenerate();

  // Generate on load / reload so a freshly deserialized resource builds its
  // mesh from the restored parameters.
  void onLoad() override;
};
