#pragma once

#include "math/PhMatrix.hpp"
#include "math/PhVector.hpp"
#include "scene/composite/PhLayerComponent.hpp"

#include <optional>
#include <vector>

/**
 * @brief Draws a layer with all the layers in it out along the way it moves
 *
 * As a camera sees it whose shutter is open for a part of each frame: from
 * where it was a little before to where it is, moved, turned and scaled, by
 * itself or with the layers it is in. As one picture, as a Group
 * (PhGroupLayerComponent) makes it.
 *
 * What moves within the layer (another layer, letters, the points of a shape)
 * is as sharp as it is. A layer in it may have one of its own, which is then of
 * how it moves within this one.
 *
 * By the scene's time, so a movie rendered slowly is as blurred as one played.
 * While the scene is stopped, for it to be edited, there is none.
 */
class PH_API PhMotionBlurLayerComponent : public PhLayerComponent {
public:
  PhMotionBlurLayerComponent();
  ~PhMotionBlurLayerComponent() override;

  // How long the shutter is open: 360 is all of a frame.
  void setShutterAngle(float degrees);
  float shutterAngle() const { return _shutterAngle; }

  // Whether it moved while the shutter was open.
  bool moves() const { return _frames > 0.0f && _shutterAngle > 0.0f; }
  // Its world matrix as it was: 0 now and 1 when the shutter opened. Only as it
  // moved within `within`, one of the layers it is in, or its canvas.
  PhMatrix4f worldAt(float back, const PhLayer *within = nullptr) const;

  bool drawsAsOne() const override { return true; }
  void onUpdateContent() override;

private:
  // Where a layer is in its parent.
  struct Pose {
    const PhLayer *layer = nullptr;
    PhVector2f position;
    float rotation = 0.0f;
    PhVector2f scale;
    bool operator==(const Pose &) const = default;
  };
  // This one, and all it is in up to its canvas.
  using Poses = std::vector<Pose>;
  static PhMatrix4f matrixOf(const Pose &before, const Pose &now, float back);

  float _shutterAngle = 180.0f;
  Poses _now, _before;
  std::optional<double> _last; // PhScene::contentTime
  float _frames = 0.0f;        // as a part of the step between them; 0: still
  float _way = 0.0f;           // it went in the last step
};