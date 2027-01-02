#pragma once

#include "math/PhMatrix.hpp"
#include "math/PhRect.hpp"
#include "math/PhVector.hpp"

#include <cstdint>
#include <memory>
#include <vector>

class PhComponent2d;
class PhNode2d;
class PhScene2d;

// All that takes part in a 2D scene -- the enabled components of its active
// nodes -- with where each is, kept from one picture to the next: only what
// told of a change (PhObjectChanges) is looked at again, and only what a view
// may show is drawn. Else a level of ten thousand tiles takes as long with
// twenty of them in view as with all.
class PhDrawList2d {
public:
  PhDrawList2d();
  ~PhDrawList2d();

  struct Shown {
    PhComponent2d *component = nullptr;
    PhMatrix4f world; // of its node
  };
  // What draws and `viewProjection` may show, as far as it is known what it
  // covers, in sorting order and then tree order. All there is without one.
  std::vector<Shown> drawn(const PhScene2d &scene,
                           const PhMatrix4f *viewProjection = nullptr);
  // What has a gizmo (PhComponent2d::drawGizmo) that `viewProjection` may
  // show, in tree order.
  std::vector<PhComponent2d *> gizmos(const PhScene2d &scene,
                                      const PhMatrix4f &viewProjection);
  // Of the sprites, one for each texture they show: a level of ten thousand
  // tiles has a picture or two to keep current.
  std::vector<PhComponent2d *> pictured(const PhScene2d &scene);

  // As PhScene2d::pickNode and pickNodesInRect.
  PhNode2d *at(const PhScene2d &scene, const PhVector2f &world,
               uint32_t excludeFlags);
  std::vector<PhNode2d *> in(const PhScene2d &scene, const PhRectf &area,
                             uint32_t excludeFlags);

private:
  struct Impl;
  std::unique_ptr<Impl> _impl;
};

// Round `local` as `world` places it.
PhRectf phWorldRect(const PhMatrix4f &world, const PhRectf &local);