#pragma once

#include "core/PhRef.hpp"
#include "math/PhMatrix.hpp"
#include "math/PhVector.hpp"
#include "reflection/PhApi.hpp"
#include "reflection/PhVariant.hpp"
#include "render/PhShaderGraphInputs.hpp"
#include "scene/3d/PhComponent3d.hpp"

#include <cstdint>
#include <memory>
#include <string>

class PhGeometryGraphResource;
struct PhDistanceField;

// Shows the solid of a geometry graph where its node is: a shape with no mesh,
// found along the ray of each pixel (PhGeometryGraphResource). It is lit, casts
// shadows and hides what is behind it as a mesh does, in a box of its own that
// nothing of it reaches out of.
//
// ⚠️ Its cost is by the pixels the box covers, not by what is in it: a box no
// larger than the shape is the cheapest. Its outline has no part in MSAA, which
// does not see what a shader finds.
class PH_API PhSolidComponent3d : public PhComponent3d {
private:
  struct Impl;
  std::unique_ptr<Impl> _impl;

  template <typename T>
  void change(T &held, const T &value, const char *property) {
    if (held == value)
      return;
    held = value;
    notifyPropertyChanged(property);
  }

public:
  using Textures = PhShaderGraphInputs::Textures;
  using Luts = PhShaderGraphInputs::Luts;

  PhSolidComponent3d();
  ~PhSolidComponent3d() override;

  PhSolidComponent3d(const PhSolidComponent3d &) = delete;
  PhSolidComponent3d &operator=(const PhSolidComponent3d &) = delete;

  PhRef<PhGeometryGraphResource> graph() const;
  void setGraph(PhRef<PhGeometryGraphResource> graph);

  // As a graph material's (PhGraphMaterial3dResource).
  const PhVariant &values() const;
  void setValues(const PhVariant &values);
  void setValue(const std::string &name, const PhVariant &value);
  Textures textures() const;
  void setTextures(const Textures &textures);
  void setTexture(const std::string &name,
                  std::shared_ptr<PhTextureResource> texture);
  // Likewise its colour lookup tables.
  Luts luts() const;
  void setLuts(const Luts &luts);
  void setLut(const std::string &name, std::shared_ptr<PhColorLutResource> lut);
  bool hasLuts() const;
  PhVariant parameters() const;

  // The sides of its box, round the node.
  const PhVector3f &size() const;
  void setSize(const PhVector3f &size);
  int steps() const;
  void setSteps(int steps);
  float tolerance() const;
  void setTolerance(float metres);
  float stride() const;
  void setStride(float share);
  // That box in the world; not valid on no node.
  PhAABB worldBox() const;
  bool castShadows() const;
  void setCastShadows(bool castShadows);

  // Bits: particles and smoke run into it where their own mask has one of them
  // (PhParticleComponent3d::collisionMask). 0 for none.
  uint32_t collisionLayer() const;
  void setCollisionLayer(uint32_t layer);

  // How far places are from its shape, in metres round the node in `frame`,
  // which has the node's scale taken out; that is in the field, and in `half`,
  // half of its box. No field where there is nothing to show, or none yet: it
  // comes from the GPU some frames after it was first asked for, and again
  // whenever the shape is another (PhSolidFieldBaker).
  struct Measured {
    std::shared_ptr<const PhDistanceField> field;
    PhMatrix4f frame = PhMatrix4f::Identity();
    PhVector3f half = PhVector3f::Zero();
  };
  Measured measured() const;
  // Whether there is one to come.
  bool isMeasuring() const;

  bool hasLiveContent() const override;
  void onUpdateContent() override;
  void render3d(const PhRender3dContext &context) override;
  void renderDepth3d(const PhDepthRender3dContext &context) override;
  bool takeMotion3d(PhGpuCommandBuffer &commandBuffer, double time,
                    double previousTime) override;
  void renderMotion3d(PhGpuCommandBuffer &commandBuffer,
                      const PhMotionView &view) override;
  uint64_t depthSignature() const override;
  PhAABB worldBounds() const override;
  std::optional<PhAABB> extent() const override { return worldBox(); }
  void renderGizmo(const PhEditorDrawContext &context) override;
  float pick(const PhPickContext &context) const override;
  bool pickRect(const PhRectPickContext &context) const override;
};
