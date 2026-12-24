#pragma once

#include "scene/composite/PhLayerComponent.hpp"

/**
 * @brief Puts a layer with all the layers in it out of focus
 *
 * As one picture, which its layer's opacity then fades as a whole, as a Group
 * (PhGroupLayerComponent) does. On a canvas's node it is all of the canvas.
 */
class PH_API PhBlurLayerComponent : public PhLayerComponent {
public:
  PhBlurLayerComponent();
  ~PhBlurLayerComponent() override;

  // About how far a point spreads, in the layer's pixels.
  void setRadius(float radius);
  float radius() const { return _radius; }
  // Of the Gaussian it is, as Figma and After Effects have it.
  float sigma() const { return _radius * 0.5f; }

  bool drawsAsOne() const override { return true; }

private:
  float _radius = 10.0f;
};
