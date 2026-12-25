#pragma once

#include "math/PhVector.hpp"
#include "reflection/PhApi.hpp"

#include <span>
#include <vector>

class PhLayer;
class PhSceneComposite;

// Every line a 2D drag can land on, in world coordinates.
//
// Two lists rather than points: the axes snap independently, which is what lets
// an edge line up on one axis while it is still free on the other. How near
// counts is not decided here -- the drag owns that, so one reach serves every
// kind of snap and two of them cannot disagree.
//
// What each kind of thing offers:
//
// | canvas          | edges and centre | the surface is what content sits
// |                 |                  | inside, its middle is what content
// |                 |                  | centres on |
// | layer           | centre           | a layer's edges are wherever its
// |                 |                  | content happens to end; its middle is
// |                 |                  | a thing to line another layer up with
// | guide           | its lattice      | that is what a guide is |
//
// Every `dragged` node (a selection moves as one) and everything under them is
// skipped. A node's own lines sit exactly
// where the node already is, so they would win every contest by a zero-length
// move and nothing would ever snap to anything else.
//
// Empty while the scene has snapping switched off. The switch is read here
// rather than at each call site, so a drag cannot forget it.
PH_API void phCollectLayerSnapLines(const PhSceneComposite &scene,
                                    std::span<const PhLayer *const> dragged,
                                    std::vector<float> &outX,
                                    std::vector<float> &outY);

// A place of the world on the nearest of those lines, each axis for itself, as
// far as one is within that many pixels of the view.
PH_API PhVector2f phSnapToLayerLines(const PhSceneComposite &scene,
                                     std::span<const PhLayer *const> dragged,
                                     const PhVector2f &world, float reachPx);
