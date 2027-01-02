#pragma once

#include "gpu/PhGpuTexture.hpp"
#include "math/PhMatrix.hpp"
#include "math/PhRect.hpp"
#include "math/PhVector.hpp"
#include "reflection/PhApi.hpp"
#include "scene/PhComponent.hpp"

#include <optional>
#include <type_traits>

class PhNode2d;
class PhPrimitiveBatch;
class PhSpriteBatch2d;

// One pass of a 2D scene into a picture: what every drawable is handed.
struct PhDraw2dContext {
  // What it draws goes in here, and is drawn once all have been asked.
  PhSpriteBatch2d &sprites;
  // World -> clip of the camera (or the editor's view) drawing.
  PhMatrix4f viewProjection;
  // The pass being drawn into, which every pipeline has to be built for.
  PhGpuTextureFormat colorFormat = PhGpuTextureFormat::RGBA8;
  PhGpuSampleCount sampleCount = PhGpuSampleCount::Count1;
  // The editor's view rather than a camera's picture.
  bool editor = false;
  // The node of the one that draws -> world.
  PhMatrix4f world = PhMatrix4f::Identity();
};

// What the editor draws over a view, in world units: lines and outlines a
// component adds to one shared batch.
struct PhGizmo2dContext {
  PhPrimitiveBatch &batch;
  PhMatrix4f viewProjection;
  // How long one screen pixel is in world units: what keeps a gizmo the same
  // size on screen at every zoom.
  float worldPerPixel = 1.0f;
  bool selected = false;
};

// A pointer on a 2D scene: where in the world, which button, which device
// (the press and its release share one), and how far a wheel turned.
struct PH_API PhPointerEvent2d {
  PhVector2f position{0.0f, 0.0f};
  int button = 0; // 0 left, 1 middle, 2 right
  int pointer = 0;
  PhVector2f scroll{0.0f, 0.0f}; // notches; +y away from the user
};

/**
 * @brief A component of a 2D scene
 *
 * The scene draws every enabled component of every active node, in sorting
 * order and then tree order (a later sibling draws over an earlier one), so a
 * drawable writes draw2d() and nothing else.
 */
class PH_API PhComponent2d : public PhComponent {
protected:
  void onOwnerChanged() override;

public:
  PhComponent2d();
  ~PhComponent2d() override;

  PhNode2d *node() const;

  template <typename T> static void noteKind(PhTypeInfo &type) {
    PhComponent::noteKind<T>(type);
    if constexpr (requires { &T::draw2d; })
      if constexpr (std::is_same_v<decltype(&T::draw2d),
                                   decltype(&PhComponent2d::draw2d)>)
        noteLeftAsIs(type, Pass::Draw);
    if constexpr (requires { &T::drawGizmo; })
      if constexpr (std::is_same_v<decltype(&T::drawGizmo),
                                   decltype(&PhComponent2d::drawGizmo)>)
        noteLeftAsIs(type, Pass::Gizmo);
  }

  // Drawables override this.
  virtual void draw2d(const PhDraw2dContext & /*context*/) {}
  // Lower draws first. Equal orders keep the tree's order.
  virtual int sortingOrder() const { return 0; }

  // What this component covers in its node's own frame, for picking and the
  // editor's outline. None for what has no extent (a camera, a script).
  virtual std::optional<PhRectf> localBounds() const { return std::nullopt; }

  // Editor-only lines over the view (a camera's frame).
  virtual void drawGizmo(const PhGizmo2dContext & /*context*/) {}

  // The 2D physics, to every component of the two nodes whose bodies (or
  // whose world) began or stopped touching, and of a sensor's and what
  // entered or left it. `other` is the other side's node.
  virtual void onContactBegin(PhNode2d *other);
  virtual void onContactEnd(PhNode2d *other);
  virtual void onSensorEnter(PhNode2d *other);
  virtual void onSensorExit(PhNode2d *other);

  // A pointer on the scene's picture while it plays (PhScene2d::pointer), to
  // every component of the frontmost node under it: Enter and Exit as it comes
  // over and leaves, Down where it is pressed, then Move and Up to the node
  // pressed until it is released, wherever the pointer is. Scroll goes to
  // the node under it.
  virtual void onPointerDown(const PhPointerEvent2d &event);
  virtual void onPointerUp(const PhPointerEvent2d &event);
  virtual void onPointerEnter(const PhPointerEvent2d &event);
  virtual void onPointerExit(const PhPointerEvent2d &event);
  virtual void onPointerMove(const PhPointerEvent2d &event);
  virtual void onPointerScroll(const PhPointerEvent2d &event);
};
