#pragma once

#include "core/PhRef.hpp"
#include "math/PhVector.hpp"
#include "reflection/PhApi.hpp"
#include "reflection/PhVariant.hpp"
#include "render/PhShaderGraphInputs.hpp"
#include "scene/3d/PhComponent3d.hpp"

#include <memory>
#include <string>

class PhSolidGraphResource;

// Shows a solid graph where its node is: a shape with no mesh, found along the
// ray of each pixel (PhSolidGraphResource). It is lit, casts shadows and hides
// what is behind it as a mesh does, in a box of its own that nothing of it
// reaches out of.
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

  PhSolidComponent3d();
  ~PhSolidComponent3d() override;

  PhSolidComponent3d(const PhSolidComponent3d &) = delete;
  PhSolidComponent3d &operator=(const PhSolidComponent3d &) = delete;

  PhRef<PhSolidGraphResource> graph() const;
  void setGraph(PhRef<PhSolidGraphResource> graph);

  // As a graph material's (PhGraphMaterial3dResource).
  const PhVariant &values() const;
  void setValues(const PhVariant &values);
  void setValue(const std::string &name, const PhVariant &value);
  Textures textures() const;
  void setTextures(const Textures &textures);
  void setTexture(const std::string &name,
                  std::shared_ptr<PhTextureResource> texture);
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

  bool hasLiveContent() const override;
  void onUpdateContent() override;
  void render3d(const PhRender3dContext &context) override;
  void renderDepth3d(const PhDepthRender3dContext &context) override;
  uint64_t depthSignature() const override;
  PhAABB worldBounds() const override;
  void renderGizmo(const PhEditorDrawContext &context) override;
  float pick(const PhPickContext &context) const override;
  bool pickRect(const PhRectPickContext &context) const override;
};
