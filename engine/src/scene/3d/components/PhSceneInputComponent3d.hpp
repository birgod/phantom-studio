#pragma once

#include "math/PhVector.hpp"
#include "reflection/PhApi.hpp"
#include "scene/3d/PhComponent3d.hpp"

#include <memory>
#include <string>

/**
 * @brief A screen in a 3D scene that shows what the scene is given
 *
 * What PhSceneInputLayerComponent is in a composite: an opening known by its
 * node's name, which a Scene Flow wires to a canvas or a camera of another
 * scene (PhFlowSceneNode). An LED wall of a stage shows the show that way,
 * whichever is on.
 *
 * It is drawn as it is, without the light of the scene, on a square one unit
 * wide and high: the node's scale gives it its shape.
 */
class PH_API PhSceneInputComponent3d : public PhComponent3d {
private:
  struct Impl;
  std::unique_ptr<Impl> _impl;

  bool ensureGpu();

public:
  PhSceneInputComponent3d();
  ~PhSceneInputComponent3d() override;

  PhSceneInputComponent3d(const PhSceneInputComponent3d &) = delete;
  PhSceneInputComponent3d &operator=(const PhSceneInputComponent3d &) = delete;

  // Pixels to draw a camera in. A canvas has its own.
  void setResolution(const PhVector2i &resolution);
  PhVector2i resolution() const;

  // What it is wired to, for a person to read; empty while it is not.
  std::string wiredTo() const;

  void render3d(const PhRender3dContext &context) override;
  bool hasLiveContent() const override;
  void onUpdateContent() override;
  void onStop() override;
  void onUnload() override;
};