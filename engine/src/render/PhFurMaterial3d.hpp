#pragma once

#include "core/PhColor.hpp"
#include "render/PhFur.hpp"
#include "resource/3d/PhSurfaceMaterial3dResource.hpp"

// What a PhFur is drawn with: each strand as MaterialX has hair
// (chiang_hair_bsdf), and less light the further down it is between the others.
// For a component's own use; nobody chooses it for a mesh.
class PhFurMaterial3d final : public PhSurfaceMaterial3dResource {
public:
  struct Look {
    // For a display, at the skin and at the tip.
    PhColor rootColor{0.28f, 0.17f, 0.1f, 1.0f};
    PhColor tipColor{0.62f, 0.45f, 0.3f, 1.0f};
    float tipStart = 0.1f; // how far up the one begins to go over to the other
    float roughness = 0.35f;       // along it
    float roughnessAround = 0.35f; // and around it
    float ior = 1.55f;
    float cuticleAngle = 3.6f; // degrees its scales stand off it
    PhColor sheen{1.0f, 1.0f, 1.0f, 1.0f};
    float scatter = 0.75f; // how much of the light goes on between the strands
    bool operator==(const Look &) const = default;
  };

  PhFurMaterial3d();

  Look look;
  // Of the next draw.
  const PhFur *fur = nullptr;
  PhFur::View view;

protected:
  const char *fragmentShaderName() const override { return "fur"; }
  const char *vertexShaderName() const override { return "fur"; }
  uint32_t vertexUniformBufferCount() const override { return 2; }
  uint32_t vertexStorageBufferCount() const override { return 2; }
  void bindVertexParameters(PhGpuCommandBuffer &commands,
                            const PhMaterialRenderContext &context) override;
  uint32_t fragmentSamplerCount() const override { return 7; }
  bool usesLighting() const override { return true; }
  bool usesEnvironment() const override { return true; }
  // No other knows what its vertices say; it is grey itself.
  bool findsItsShape() const override { return true; }
  uint32_t environmentSamplerSlot() const override { return 2; }
  void bindParameters(PhGpuCommandBuffer &commands,
                      const PhMaterialRenderContext &context) override;
};
