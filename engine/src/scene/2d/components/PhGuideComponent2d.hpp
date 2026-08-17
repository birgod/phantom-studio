#pragma once

#include "PhApi.hpp"
#include "PhColor.hpp"
#include "PhComponent2d.hpp"
#include "PhVector.hpp"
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
class PH_API PhGuideComponent2d : public PhComponent2d {
private:
  struct Impl;
  std::unique_ptr<Impl> _impl;

public:
  PhGuideComponent2d();
  ~PhGuideComponent2d() override;

  PhGuideComponent2d(const PhGuideComponent2d &) = delete;
  PhGuideComponent2d &operator=(const PhGuideComponent2d &) = delete;

  void setRows(int rows);
  int getRows() const;
  void setColumns(int columns);
  int getColumns() const;

  void setColor(const PhColor &color);
  PhColor getColor() const;

  // Whether dragging snaps to these lines.
  void setSnapEnabled(bool enabled);
  bool isSnapEnabled() const;
  // How near a line has to be, in world units, before a drag takes it.
  void setSnapDistance(float distance);
  float getSnapDistance() const;

  // The guide lines in world coordinates, as the values a coordinate can snap
  // to. Two lists rather than points: the axes snap independently, which is
  // what lets an edge line up on one axis while it is still free on the other.
  void collectSnapLines(std::vector<float> &outX,
                        std::vector<float> &outY) const;

  void renderOverlay(PhGpuCommandBuffer &cb, const PhMatrix4f &ortho) override;
  void onStart() override;
  void onStop() override;
};

// The nearest guide line to `world` across every guide in the scene, or `world`
// unchanged where nothing is near enough. Each axis is decided on its own.
//
// Free function rather than a method on the scene: snapping is a question the
// drag asks, and the scene has no reason to know the answer exists.
PH_API PhVector2f phSnapToGuides(const class PhScene2d &scene,
                                 const PhVector2f &world);
