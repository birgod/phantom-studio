#pragma once

#include "event/PhEvent.hpp"
#include "math/PhVector.hpp"
#include "reflection/PhApi.hpp"
#include "scene/composite/PhLayerComponent.hpp"

#include <cstdint>
#include <memory>
#include <string>

class PhLayer;
class PhSceneComposite;
class PhTextLayerComponent;

// Drags out a box that becomes a shape or a text, in the editor's view: on the
// root of the scene and one of its priority handlers while it is the tool.
//
// A shape is as large as the box: Shift has it as wide as high, and Alt around
// where the press was. A text is as wide, and has its lines broken there. A
// click makes a shape of its usual size around it, a text that begins there, or
// takes up the text it is on. Ctrl leaves out snapping, and whole pixels.
//
// What it makes goes into the canvas it began on, as one undoable step.
class PH_API PhBoxToolLayerComponent : public PhLayerComponent {
public:
  enum class Makes : uint8_t { Rectangle, Ellipse, Polygon, Star, Text };

  // A layer it is done with.
  struct Drawn {
    std::string layerId;
    bool isNew = false; // else a text that was there
  };

private:
  struct Impl;
  std::unique_ptr<Impl> _impl;

public:
  PhBoxToolLayerComponent();
  ~PhBoxToolLayerComponent() override;

  PhBoxToolLayerComponent(const PhBoxToolLayerComponent &) = delete;
  PhBoxToolLayerComponent &operator=(const PhBoxToolLayerComponent &) = delete;

  Makes makes() const;
  void setMakes(Makes makes);

  // Whether a box is held. Any thread may ask.
  bool isDragging() const;
  // Lets go of it, and nothing is made.
  void cancel();
  // The mouse is somewhere else.
  void leave();

  // What was made since this was last asked, or none (an empty id).
  Drawn takeDrawn();

  bool onEvent(const PhEvent &event) override;
  void renderOverlay(PhGpuCommandBuffer &cb, const PhMatrix4f &ortho) override;

protected:
  void onStop() override;

private:
  PhSceneComposite *sceneComposite() const;
  bool onMouseButton(const PhMouseButtonEvent &event);
  bool onMouseMove(const PhMouseMoveEvent &event);
  void commit();
  void makeShape();
  void makeText();
};
