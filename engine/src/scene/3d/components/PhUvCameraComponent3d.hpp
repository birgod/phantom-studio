#pragma once

#include "core/PhRef.hpp"
#include "math/PhVector.hpp"
#include "reflection/PhApi.hpp"
#include "scene/3d/PhComponent3d.hpp"

class PhNode3d;
class PhRenderTextureResource;

// Photographs a thing laid out flat: each point of its surface where its
// texture coordinates say, with its materials and the scene's light on it, so
// that the picture is a texture of the thing as it is seen.
//
// Not a PhCameraComponent3d, which sees along a frustum. Where the node stands
// is only where highlights and reflections are seen from.
class PH_API PhUvCameraComponent3d : public PhComponent3d {
public:
  // The meshes of a node and of those under it. They share the picture, as
  // parts of a model share a texture.
  void setSubject(PhRef<PhNode3d> subject);
  PhRef<PhNode3d> subject() const { return _subject; }

  void setResolution(const PhVector2i &resolution);
  PhVector2i resolution() const { return _resolution; }
  float aspectRatio() const;

  // How far round each part its colours go on, in pixels.
  void setBorder(int pixels);
  int border() const { return _border; }
  void setFlipsX(bool flips);
  bool flipsX() const { return _flipsX; }
  void setFlipsY(bool flips);
  bool flipsY() const { return _flipsY; }

  void setTargetTexture(PhRef<PhRenderTextureResource> texture);
  PhRef<PhRenderTextureResource> targetTexture() const { return _target; }

  void renderGizmo(const PhEditorDrawContext &context) override;
  float pick(const PhPickContext &context) const override;
  bool pickRect(const PhRectPickContext &context) const override;

private:
  PhVector3f place() const;

  PhRef<PhNode3d> _subject;
  PhVector2i _resolution{2048, 2048};
  int _border = 8;
  bool _flipsX = false;
  bool _flipsY = false;
  PhRef<PhRenderTextureResource> _target;
};
