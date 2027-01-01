#pragma once

#include "core/PhColor.hpp"
#include "core/PhRef.hpp"
#include "math/PhMatrix.hpp"
#include "math/PhVector.hpp"
#include "reflection/PhApi.hpp"
#include "render/PhSmokeShadows.hpp"
#include "render/PhVolumeDraw.hpp"
#include "scene/3d/PhComponent3d.hpp"

#include <cstdint>
#include <optional>

class PhGpuTexture;
class PhVolumeMaterialResource;
template <typename T> class PhType;

// Smoke in a box, to be seen: worked out here (PhVolumeFieldComponent3d) or
// read from files (PhVolumeRendererComponent3d). What it looks like, and its
// part in the scene's lights.
//
// It is lit and stands in the shadows of the scene and in its own; it takes
// light from things and floors, and from other smoke. It moves as a whole with
// its node, whose scale stretches it. Of others that let light through it is
// before or behind all at once, by the tree's order.
class PH_API PhDrawnVolume3d : public PhComponent3d {
public:
  PhDrawnVolume3d();
  ~PhDrawnVolume3d() override;

  // What it looks like: plain smoke without one. The opacity and the tint here
  // multiply the material's.
  PhRef<PhVolumeMaterialResource> material() const;
  void setMaterial(PhRef<PhVolumeMaterialResource> material);
  float opacity() const { return _opacity; }
  void setOpacity(float opacity);
  const PhColor &tint() const { return _tint; }
  void setTint(const PhColor &tint);
  // Metres from the sides of the box that it gets thinner in.
  float edgeSoftness() const { return _edgeSoftness; }
  void setEdgeSoftness(float metres);
  int steps() const { return _steps; }
  void setSteps(int steps);
  bool castShadows() const { return _castShadows; }
  void setCastShadows(bool castShadows);

  // What is there to see of it, as PhVolumeSolver::smoke; null for nothing. And
  // how, but for the view.
  virtual PhGpuTexture *shownSmoke() const = 0;
  virtual PhVolumeDraw drawnBox() const = 0;
  // The box it is in, whose middle is 0, also while there is nothing to see:
  // what is clicked on and outlined. No size: there is none.
  virtual PhMatrix4f boxMatrix() const = 0;
  virtual PhVector3f boxSize() const = 0;

  // What gets in the way of the scene's lights: nothing while there is none or
  // it casts no shadows.
  std::optional<PhSmokeCaster> shadowCaster() const;

  bool drawsInPass(PhRender3dPass pass) const override;
  bool readsSceneDepth() const override;
  void prepareView3d(const PhRender3dContext &context) override;
  void render3d(const PhRender3dContext &context) override;
  // In a view's masks alone: what light it stops is not all or nothing
  // (shadowCaster).
  void renderDepth3d(const PhDepthRender3dContext &context) override;
  bool isMarkedSeenThrough() const override { return true; }
  void renderGizmo(const PhEditorDrawContext &context) override;
  float pick(const PhPickContext &context) const override;
  bool pickRect(const PhRectPickContext &context) const override;

protected:
  template <typename V>
  void set(V &held, const V &value, const char *property) {
    if (held == value)
      return;
    held = value;
    notifyPropertyChanged(property);
  }
  // The material's look with what is set here.
  PhVolumeLook look() const;
  // Of the last view.
  void releaseLight() { _light.release(); }

  float _opacity = 1.0f;
  float _edgeSoftness = 0.0f;
  int _steps = 128;

private:
  PhVolumeDraw drawIn(const PhRender3dContext &context) const;

  PhColor _tint{1.0f, 1.0f, 1.0f, 1.0f};
  bool _castShadows = true;
  PhRef<PhVolumeMaterialResource> _material;
  PhVolumeLight _light;
};
