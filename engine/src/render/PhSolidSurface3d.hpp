#pragma once

#include "math/PhMatrix.hpp"
#include "math/PhVector.hpp"
#include "render/PhShaderGraphInputs.hpp"
#include "resource/3d/PhSurfaceMaterial3dResource.hpp"

#include <cstdint>
#include <memory>
#include <string>
#include <vector>

class PhGpuCommandBuffer;

// Draws a solid graph (PhSolidGraphResource) with the back of the box it is in:
// a unit cube, made as large as that is by its matrix. For a component's own
// use; nobody chooses it for a mesh.
class PhSolidSurface3d final : public PhSurfaceMaterial3dResource {
public:
  // Where and how the next draws are made.
  struct Place {
    // The solid's space to the world; it can be turned back.
    PhMatrix4f world = PhMatrix4f::Identity();
    PhVector3f size = PhVector3f(2.0f, 2.0f, 2.0f); // the box's sides
    int steps = 128;
    float tolerance = 0.001f;
    float stride = 1.0f;

    PhMatrix4f box() const; // of the unit cube, to the world
    bool isFlat() const;    // there is no inside to draw
  };

  PhSolidSurface3d();

  PhShaderGraphInputs inputs;
  Place place;

  // There is a shader to draw with.
  bool isReady() const;

  // Into a depth map, a light's or a view's, with the cube's buffers bound.
  // False when there is nothing to draw with.
  bool bindDepth(PhGpuCommandBuffer &commands, const PhMatrix4f &viewProjection,
                 double time);
  // Of all that bindDepth draws with; 0 when it draws nothing.
  uint64_t depthSignature(double time) const;

  // Lets go of what was made of a shader that another has replaced
  // (PhCompiledGraphResource::Drawing).
  static void dropShader(const std::string &name);

protected:
  void beginDraw() override;
  const char *fragmentShaderName() const override;
  uint32_t fragmentSamplerCount() const override;
  uint32_t environmentSamplerSlot() const override;
  bool usesLighting() const override { return true; }
  bool usesEnvironment() const override { return true; }
  bool cullsFrontFaces() const override { return true; }
  void bindParameters(PhGpuCommandBuffer &commands,
                      const PhMaterialRenderContext &context) override;

private:
  // PhShaderGraphProgram's b0.
  std::vector<uint8_t> blockOf(const PhShaderGraphProgram &program,
                               const PhShaderGraphInputs::Given &given,
                               const PhMatrix4f &viewProjection,
                               const PhVector3f &camera, double time) const;

  // The shader of the draw being made (beginDraw).
  std::shared_ptr<const PhShaderGraphProgram> _program;
};
