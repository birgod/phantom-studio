#pragma once

#include "core/PhColor.hpp"
#include "core/PhDiagnostic.hpp"
#include "core/PhRef.hpp"
#include "math/PhVector.hpp"
#include "reflection/PhApi.hpp"
#include "render/PhFur.hpp"
#include "render/PhFurMaterial3d.hpp"
#include "scene/3d/PhComponent3d.hpp"

#include <cstdint>
#include <memory>

class PhMesh3d;
class PhMesh3dResource;
class PhNode3d;
class PhTextureResource;

// Fur, hair or grass on its node's mesh, which it stays on however that bends.
// It lies as it is combed, or along lines that are drawn for it. While the
// scene plays it swings, is blown about by Particle Forces, and lies over what
// touches it.
//
// Lengths are metres of the world, whatever the scale of the node.
class PH_API PhFurComponent3d : public PhComponent3d {
public:
  using Groom = PhFurRoots::Groom;
  using Style = PhFur::Style;
  using Swing = PhFur::Swing;
  using Look = PhFurMaterial3d::Look;

  PhFurComponent3d();
  ~PhFurComponent3d() override;

  // `unit` is the node's, and `length` the style's.
  const Groom &groom() const { return _groom; }
  template <typename V>
  void change(V Groom::*member, V value, const char *property) {
    set(_groom.*member, value, property);
  }
  const Style &style() const { return _style; }
  template <typename V>
  void change(V Style::*member, V value, const char *property) {
    set(_style.*member, value, property);
  }
  // Without what it touches, which is the scene's.
  const Swing &swing() const { return _swing; }
  template <typename V>
  void change(V Swing::*member, V value, const char *property) {
    set(_swing.*member, value, property);
  }
  const Look &look() const { return _look; }
  template <typename V>
  void change(V Look::*member, V value, const char *property) {
    set(_look.*member, value, property);
  }

  float width() const { return _width; } // of a strand at the skin, metres
  void setWidth(float metres);
  float tipWidth() const { return _tipWidth; } // of that
  void setTipWidth(float share);
  // In pixels: thinner ones are drawn so wide, and as many fewer of them.
  float leastPixels() const { return _leastPixels; }
  void setLeastPixels(float pixels);

  // A node whose mesh is lines, a Geometry Graph's or a Spline's: they are how
  // the fur lies and how long it is, in place of the comb and the length.
  PhRef<PhNode3d> guides() const { return _guides; }
  void setGuides(PhRef<PhNode3d> node);
  PhRef<PhTextureResource> lengthMap() const;
  void setLengthMap(PhRef<PhTextureResource> map);
  PhRef<PhTextureResource> colorMap() const;
  void setColorMap(PhRef<PhTextureResource> map);

  // Times the earth's.
  float gravityScale() const { return _gravityScale; }
  void setGravityScale(float times);
  uint32_t forceMask() const { return _forceMask; }
  void setForceMask(uint32_t mask);
  uint32_t collisionMask() const { return _collisionMask; }
  void setCollisionMask(uint32_t mask);
  bool castShadows() const { return _castShadows; }
  void setCastShadows(bool casts);

  const PhFur &fur() const { return _fur; }
  PhDiagnostic status() const { return _status.get(); }

  bool hasLiveContent() const override;
  void lateUpdateContent() override;
  void render3d(const PhRender3dContext &context) override;
  void renderDepth3d(const PhDepthRender3dContext &context) override;
  uint64_t depthSignature() const override;
  PhAABB drawnBounds() const override { return _bounds; }
  PhAABB worldBounds() const override;
  bool takeMotion3d(PhGpuCommandBuffer &commandBuffer, double time,
                    double previousTime) override;
  void renderMotion3d(PhGpuCommandBuffer &commandBuffer,
                      const PhMotionView &view) override;

protected:
  void onStart() override;
  void onStop() override;
  void onUpdate(double deltaTime) override;
  void onUpdateContent() override;

private:
  // What the roots were grown by. They stay while the scene plays, for the mesh
  // may be another every frame, with the same triangles.
  struct Grown {
    std::weak_ptr<const PhMesh3d> mesh, lines;
    Groom groom;
    PhMatrix4f toMesh = PhMatrix4f::Identity(); // of the lines
    uint32_t vertices = 0;
    uint64_t triangles = 0;
  };

  template <typename V>
  void set(V &member, const V &value, const char *property) {
    if (member == value)
      return;
    member = value;
    notifyPropertyChanged(property);
  }
  void grow(const std::shared_ptr<const PhMesh3d> &mesh);
  PhFur::View viewOf(const PhMatrix4f &viewProjection, float height) const;
  PhDiagnostic diagnostic(bool isUpdated) const;

  Groom _groom;
  Style _style;
  Swing _swing;
  Look _look;
  float _width = 0.0008f;
  float _tipWidth = 0.2f;
  float _leastPixels = 1.0f;
  PhRef<PhNode3d> _guides;
  PhRef<PhTextureResource> _lengthMap, _colorMap;
  uint64_t _mapsVersion = 0;
  float _gravityScale = 1.0f;
  uint32_t _forceMask = 1;
  uint32_t _collisionMask = 1;
  bool _castShadows = true;

  PhFur _fur;
  PhFurMaterial3d _material;
  Grown _grown;
  bool _hasNoLines = false; // though there are to be some
  PhAABB _bounds;
  double _passed = 0.0;
  PhStatus _status{this};
};
