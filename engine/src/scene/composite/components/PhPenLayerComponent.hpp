#pragma once

#include "event/PhEvent.hpp"
#include "math/PhVector.hpp"
#include "reflection/PhApi.hpp"
#include "scene/composite/PhLayerComponent.hpp"

#include <cstdint>
#include <memory>
#include <string>

class PhSceneComposite;

// Draws a path point by point, in the editor's view: on the root of the scene
// and one of its priority handlers while the pen is the tool.
//
// A click is a corner; a press that is dragged a round point, whose handles
// follow the mouse. A press on the first point closes the path. One on the last
// point gives the way on from there a handle of its own, or takes it away.
// Shift keeps to steps of 45 degrees. Alt leaves out snapping, and moves one
// handle alone while it is dragged.
//
// What was drawn becomes a Shape layer around it, in the canvas it began on, as
// one undoable step: filled where it is closed, else a line.
class PH_API PhPenLayerComponent : public PhLayerComponent {
private:
  struct Impl;
  std::unique_ptr<Impl> _impl;

public:
  PhPenLayerComponent();
  ~PhPenLayerComponent() override;

  PhPenLayerComponent(const PhPenLayerComponent &) = delete;
  PhPenLayerComponent &operator=(const PhPenLayerComponent &) = delete;

  // Whether there is a path that is not done. Any thread may ask.
  bool isDrawing() const;

  // The layer whose open path goes on where one of its ends is pressed: the
  // selected one, or that which was drawn last.
  void setContinued(std::string layerId);

  // Done with the path as it is, open. A single point is none.
  void finish();
  // Takes the last point back, and with the first one the path.
  void takeBack();
  // The mouse is somewhere else.
  void leave();

  // The layer whose path was done since this was last asked, or nothing.
  std::string takeDrawn();

  bool onEvent(const PhEvent &event) override;
  void renderOverlay(PhGpuCommandBuffer &cb, const PhMatrix4f &ortho) override;

protected:
  void onStop() override;

private:
  PhSceneComposite *sceneComposite() const;

  bool onMouseButton(const PhMouseButtonEvent &event);
  bool onMouseMove(const PhMouseMoveEvent &event);
  void press(const PhVector2f &viewportMouse, uint32_t modifiers);
  void drag(const PhVector2f &viewportMouse, uint32_t modifiers);

  // Begins with the path of the layer to go on with where the mouse is on an
  // end of it.
  bool pickUp(const PhVector2f &viewportMouse);
  void commit(bool closed);
  void commitContinued(bool closed);
  void commitNew(bool closed);
};
