#pragma once

#include "core/PhColor.hpp"
#include "math/PhVector.hpp"
#include "resource/3d/PhSurfaceMaterial3dResource.hpp"

class PhWaterRipples;
class PhWaterWaves;

// What a PhWaterMesh is drawn with where nobody gave it a material: clear at
// the shore and of its own colour where it is deep, and as finely ruffled as
// its waves are, however wide the mesh is there. For a component's own use;
// nobody chooses it for a mesh.
class PhWaterMaterial3d final : public PhSurfaceMaterial3dResource {
public:
  struct Look {
    PhColor color{0.005f, 0.05f, 0.06f, 1.0f}; // linear, where it is deep
    float clarity = 3.0f;    // metres a bit more than half is left after
    float roughness = 0.04f; // of a ripple itself
    float refraction = 1.0f; // times what water bends
    PhColor foamColor{0.85f, 0.9f, 0.92f, 1.0f};
    float foam = 1.0f;
    float shoreFoam = 0.0f; // how deep it is at most where there is any, metres
    bool operator==(const Look &) const = default;
  };

  PhWaterMaterial3d();

  Look look;
  // Of the next draws; the textures are those of the moment.
  PhVector2f size{1.0f, 1.0f};
  const PhWaterWaves *waves = nullptr;
  const PhWaterRipples *ripples = nullptr;

  bool isTransparent() const override { return true; }
  bool readsSceneDepth() const override { return true; }
  bool readsSceneColor() const override { return true; }
  bool replacesWhatIsBehind() const override { return true; }

protected:
  const char *fragmentShaderName() const override { return "water"; }
  uint32_t fragmentSamplerCount() const override { return 11; }
  bool usesLighting() const override { return true; }
  bool usesEnvironment() const override { return true; }
  uint32_t environmentSamplerSlot() const override { return 6; }
  void bindParameters(PhGpuCommandBuffer &commands,
                      const PhMaterialRenderContext &context) override;
};
