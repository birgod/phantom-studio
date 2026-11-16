#pragma once

#include "core/PhRef.hpp"
#include "render/PhOutputSignal.hpp"
#include "scene/composite/PhLayerComponent.hpp"

#include <memory>

class PhOutputResource;

/**
 * @brief Sends the canvas on this node out through a device
 *
 * Added to a canvas, not a canvas of its own. The picture that leaves is the
 * one the canvas already draws, so sending one out is a single component
 * rather than a second surface and a layer routing the first into it.
 *
 * **The canvas keeps its resolution.** A device runs at the resolution its
 * resource declares (a stream's, a card's video mode, a window's size), and the
 * compositor fits the canvas into it. Choosing a device never resizes the
 * canvas: the canvas is what the content was authored at, and changing the
 * projector must not change the surface the artwork was drawn on.
 *
 * **One canvas, several devices.** Each output is its own component, so the
 * same picture can go to a stream and to a monitoring window at once. It is not
 * Unique for exactly that reason.
 *
 * Mapping -- warp, edge blend, a video wall's crop -- is a canvas the size of
 * the device that shows another canvas through a PhCanvasSourceLayerComponent
 * layer, with this component on it. Same component, same device choice; the
 * mapping surface is just another canvas.
 *
 * What is deliberately absent: which display, which card. Those are facts about
 * one machine, so they live in PhOutputBindings (User scope) keyed by the
 * device's asset id.
 */
class PH_API PhOutputLayerComponent : public PhLayerComponent {
private:
  struct Impl;
  std::unique_ptr<Impl> _impl;

public:
  PhOutputLayerComponent();
  ~PhOutputLayerComponent() override;

  PhOutputLayerComponent(const PhOutputLayerComponent &) = delete;
  PhOutputLayerComponent &operator=(const PhOutputLayerComponent &) = delete;

  // Off means nothing is sent; the canvas draws as it always does. **Off by
  // default**: adding an output is the first act of rigging one, and it should
  // not put anything on a wall before it has been pointed anywhere. During a
  // show it is also how one output goes quiet without taking the others with
  // it.
  void setOutputEnabled(bool enabled);
  bool isOutputEnabled() const;

  // The device the canvas goes out through. Null means nothing is sent.
  void setTarget(PhRef<PhOutputResource> target);
  PhRef<PhOutputResource> getTarget() const;

  // What of the canvas this device gets. For an external keyer, two outputs on
  // one canvas with a transparent background: Fill to one device, Key to the
  // other. The two are always of the same frame (PhOutputServer takes one copy
  // of the canvas for both). Default: the whole picture.
  void setSignal(PhOutputSignal signal);
  PhOutputSignal getSignal() const;

protected:
  void onLoad() override;
  void onUnload() override;
};
