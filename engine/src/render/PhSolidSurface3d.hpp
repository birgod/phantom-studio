#pragma once

#include "math/PhMatrix.hpp"
#include "math/PhVector.hpp"
#include "render/PhMeshMotion.hpp"
#include "render/PhShaderGraphInputs.hpp"
#include "resource/3d/PhSurfaceMaterial3dResource.hpp"

#include <array>
#include <cstdint>
#include <memory>
#include <string>
#include <vector>

class PhGpuBuffer;
class PhGpuCommandBuffer;
class PhGpuDevice;

// Draws a solid graph (PhGeometryGraphResource) with the back of the box it is
// in: a unit cube, made as large as that is by its matrix. For a component's
// own use; nobody chooses it for a mesh.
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

  // Into a depth map, a light's or a view's, with the cube's buffers bound,
  // ertices lying so. False when there is nothing to draw with.
  bool bindDepth(PhGpuCommandBuffer &commands, PhMeshVertexLayout vertices,
                 const PhMatrix4f &viewProjection, double time);
  // The same into what phDrawMeshMotion draws into: how far each point of it
  // came from where it was in `previousWorld`. That its shape changes is not
  // in it.
  bool bindMotion(PhGpuCommandBuffer &commands, PhMeshVertexLayout vertices,
                  const PhMotionView &view, const PhMatrix4f &previousWorld,
                  double time);
  // Of all that bindDepth draws with; 0 when it draws nothing.
  uint64_t depthSignature(double time) const;

  // A grid of places to ask how far they are from it, in metres: in the solid's
  // space, `scale` times as large.
  struct Grid {
    PhVector3f origin = PhVector3f::Zero(); // the first corner
    float cell = 1.0f;
    std::array<uint32_t, 3> corners{};
    PhVector3f scale{1.0f, 1.0f, 1.0f}; // of each axis, above 0
  };
  // Of all that measure() goes by; 0 when there is nothing to ask.
  uint64_t gridSignature(const Grid &grid, double time) const;
  // Writes a float for each corner into `to`, x first, then y. Outside any
  // pass. False when the GPU would not.
  bool measure(PhGpuDevice &device, PhGpuCommandBuffer &commands,
               const Grid &grid, double time, PhGpuBuffer &to) const;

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
  bool findsItsShape() const override { return true; }
  void bindParameters(PhGpuCommandBuffer &commands,
                      const PhMaterialRenderContext &context) override;

private:
  bool bindRays(PhGpuCommandBuffer &commands, PhMeshVertexLayout vertices,
                const PhMotionView &view, const PhMatrix4f &previousWorld,
                double time, bool motion);
  uint64_t signatureOf(const PhShaderGraphProgram &program,
                       const PhShaderGraphInputs::Given &given,
                       const std::vector<uint8_t> &block) const;
  std::vector<uint8_t> blockOf(const PhShaderGraphProgram &program,
                               const PhShaderGraphInputs::Given &given,
                               const Grid &grid, double time) const;
  // PhShaderGraphProgram's b0.
  std::vector<uint8_t> blockOf(const PhShaderGraphProgram &program,
                               const PhShaderGraphInputs::Given &given,
                               const PhMatrix4f &viewProjection,
                               const PhVector3f &camera, double time) const;

  // The shader of the draw being made (beginDraw).
  std::shared_ptr<const PhShaderGraphProgram> _program;
};
