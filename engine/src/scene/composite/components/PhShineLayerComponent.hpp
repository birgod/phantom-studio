#pragma once

#include "core/PhColor.hpp"
#include "scene/composite/PhLayerComponent.hpp"

/**
 * @brief Has a band of light go over a layer
 *
 * Over the layer and all the layers in it as one picture, as a Wipe
 * (PhWipeLayerComponent) goes over them: from one side of what there is to be
 * seen to the other. Only what is there is lit, and a glow beside it is of that
 * as well. What is white already gets no lighter; `dim` makes it darker beside
 * the band for as long as that is on its way.
 *
 * A layer may have several; the first few that are on their way count
 * (PhPictureMix::kMostShines). On a canvas it does nothing.
 */
class PH_API PhShineLayerComponent : public PhLayerComponent {
public:
  PhShineLayerComponent();
  ~PhShineLayerComponent() override;

  // From right before what it goes over, 0, to right behind it, 1: at either
  // there is nothing of it.
  void setProgress(float progress);
  float progress() const { return _progress; }
  void setColor(const PhColor &color);
  PhColor color() const { return _color; }
  // How much of that is added, 1 being all of it.
  void setIntensity(float intensity);
  float intensity() const { return _intensity; }
  // 1 is as wide as all of its way.
  void setWidth(float width);
  float width() const { return _width; }
  // How much of it is its edges, 0 to 1.
  void setSoftness(float softness);
  float softness() const { return _softness; }
  // Which way it goes in the layer, in degrees counterclockwise from the right.
  void setAngle(float degrees);
  float angle() const { return _angle; }
  // How much darker the layer is beside it, 0 to 1.
  void setDim(float dim);
  float dim() const { return _dim; }

  // There is something of it to be seen.
  bool shines() const;

  // As a Wipe's.
  bool drawsAsOne() const override;

private:
  PhColor _color{1.0f, 1.0f, 1.0f, 1.0f};
  float _progress = 0.0f;
  float _intensity = 0.5f;
  float _width = 0.3f;
  float _softness = 1.0f;
  float _angle = -20.0f;
  float _dim = 0.0f;
};
