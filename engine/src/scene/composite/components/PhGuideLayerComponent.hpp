#pragma once

#include "core/PhColor.hpp"
#include "math/PhVector.hpp"
#include "reflection/PhApi.hpp"
#include "scene/composite/PhLayerComponent.hpp"

#include <memory>
#include <vector>

/**
 * @brief A grid of guide lines to line surfaces up against
 *
 * A video wall is a set of rectangles that have to sit on an exact lattice, and
 * nudging each one into place by eye is how a seam appears. This draws the
 * lattice -- rows × columns over the node's rect -- and offers its lines for
 * dragging to snap to.
 *
 * ⚠️ **It draws in renderOverlay, never in render2d.** The first is the editor
 * viewport, the second is the surface itself, which is what leaves the machine.
 * A guide that took the second path would be projected onto the wall, and would
 * look exactly like a guide until someone saw it in the room.
 */
class PH_API PhGuideLayerComponent : public PhLayerComponent {
private:
  struct Impl;
  std::unique_ptr<Impl> _impl;

public:
  PhGuideLayerComponent();
  ~PhGuideLayerComponent() override;

  PhGuideLayerComponent(const PhGuideLayerComponent &) = delete;
  PhGuideLayerComponent &operator=(const PhGuideLayerComponent &) = delete;

  void setRows(int rows);
  int getRows() const;
  void setColumns(int columns);
  int getColumns() const;

  void setColor(const PhColor &color);
  PhColor getColor() const;

  // The guide lines in world coordinates. Empty while the component or its node
  // is disabled: switching a guide off should stop it drawing and stop it
  // pulling in one act, because to a person those are the same thing.
  //
  // Two lists rather than points: the axes snap independently, which is what
  // lets an edge line up on one axis while it is still free on the other. How
  // near counts is not decided here -- the drag owns that, and one reach for
  // every kind of snap is what makes it feel like one behaviour.
  void collectSnapLines(std::vector<float> &outX,
                        std::vector<float> &outY) const;

  // A guide covers what it is a guide for: the lattice is only useful over the
  // whole surface, and one that came up 100x100 in the corner of an output
  // would have to be resized before it guided anything.
  PhVector2f preferredLayerSize() const override;

  bool drawsSceneOverlay() const override { return true; }
  void renderOverlay(PhGpuCommandBuffer &cb, const PhMatrix4f &ortho) override;
};

// Every guide line in the scene, in world coordinates. Free function rather
// than a method on the scene: snapping is a question the drag asks, and the
// scene has no reason to know the answer exists.
PH_API void phCollectGuideLines(const class PhSceneComposite &scene,
                                std::vector<float> &outX,
                                std::vector<float> &outY);
