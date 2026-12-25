#pragma once

#include "math/PhVector.hpp"
#include "reflection/PhApi.hpp"
#include "render/PhEnvironmentMap.hpp"
#include "scene/3d/PhComponent3d.hpp"

#include <memory>

class PhGpuCommandBuffer;
class PhPanoramaRenderer;

// When a Reflection Probe looks about it.
enum class PhReflectionUpdate {
  EveryStep, // what moves moves in the reflection
  Still,     // as the scene begins, and when told to
};

// The scene as it is seen all round from where the node is, for what is about
// it to reflect: a mirror ball shows the room and who walks through it, and a
// white wall takes on the light of the screen in front of it. In place of the
// environment, for the things in its area and for those on its own node and
// under it, which are not in the picture themselves.
//
// One look is six pictures of the scene, taken before anything else of a step
// is drawn. What reflects in them is as the look before had it, so two mirrors
// that face each other go one deeper with each.
class PH_API PhReflectionProbeComponent3d : public PhComponent3d {
private:
  struct Impl;
  std::unique_ptr<Impl> _impl;

public:
  PhReflectionProbeComponent3d();
  ~PhReflectionProbeComponent3d() override;

  // Metres each way about the node, turned with it. Where areas overlap the
  // smallest is taken.
  PhVector3f size() const;
  void setSize(const PhVector3f &size);
  // The area is a room, whose walls are where they are: near them a reflection
  // is not what it is in the middle.
  bool fitsRoom() const;
  void setFitsRoom(bool fits);
  // Whether the node it is on, and what is under it, stays out of the picture.
  bool hidesNode() const;
  void setHidesNode(bool hides);
  // Bits: what it sees, as a camera's (PhCameraComponent3d::cullingMask).
  uint32_t cullingMask() const;
  void setCullingMask(uint32_t layers);
  // Bits: the nodes in one of these layers reflect it, where its area has them.
  uint32_t affects() const;
  void setAffects(uint32_t layers);

  PhReflectionUpdate update() const;
  void setUpdate(PhReflectionUpdate update);
  // Has a still one look again.
  void capture();

  float intensity() const;
  void setIntensity(float intensity);
  // Pixels along an edge of each of the six pictures: how sharp a mirror is.
  int faceSize() const;
  void setFaceSize(int size);

  void renderGizmo(const PhEditorDrawContext &context) override;
  float pick(const PhPickContext &context) const override;
  bool pickRect(const PhRectPickContext &context) const override;

  // ── For the scene ──────────────────────────────────────────────────────
  bool wantsLook() const;
  // The six pictures, to be drawn; null when the GPU has no room.
  PhPanoramaRenderer *beginLook(const PhColor &background);
  // They are drawn from `eye`: folds them into one, in `commands`.
  bool foldLook(PhGpuCommandBuffer &commands, const PhColor &background,
                const PhVector3f &eye);
  // `commands` were submitted: makes of it what surfaces are lit by.
  bool finishLook();
  // What was seen last. False before the first look.
  bool getRenderData(PhEnvironmentRenderData &out) const;
  // Whether a point of the world is in the area, and how large that is.
  bool contains(const PhVector3f &point) const;
  float volume() const;

protected:
  void onUpdate(double deltaTime) override;
  void onStart() override;
  void onStop() override;
  void onUnload() override;

private:
  PhMatrix4f toBox() const;
};
