#pragma once

#include "core/PhRef.hpp"
#include "reflection/PhApi.hpp"
#include "scene/composite/components/PhControlLayerComponent.hpp"

#include <memory>

class PhAudioClipResource;

/// An audio clip as a wave, and a stretch of it that is marked by a stroke
/// across: `start` to `end`, which a Clip Player's loopStart and loopEnd are
/// linked to. Near one of its ends a press takes that; a double click marks the
/// whole again. The wheel goes nearer and further off.
class PH_API PhWaveformLayerComponent : public PhControlLayerComponent {
private:
  struct Impl;
  std::unique_ptr<Impl> _impl;

public:
  PhWaveformLayerComponent();
  ~PhWaveformLayerComponent() override;

  PhRef<PhAudioClipResource> clip() const;
  void setClip(PhRef<PhAudioClipResource> clip);
  // In seconds. An end of 0 is the clip's own, here and below.
  double start() const;
  void setStart(double seconds);
  double end() const;
  void setEnd(double seconds);
  // Where it is being played: linked to the position of what plays it.
  double position() const;
  void setPosition(double seconds);
  // What is seen of it.
  double viewStart() const;
  void setViewStart(double seconds);
  double viewEnd() const;
  void setViewEnd(double seconds);

  // From where to where is marked, the ends worked out.
  PhVector2f marked() const;
  // Whether the wave is there to be drawn: that of a long clip is worked out
  // for a moment.
  bool isReady() const;

  // While it is on its way: drawn when it is there, also in a scene that
  // stands still.
  bool hasLiveContent() const override;
  bool takesPointer() const override { return true; }
  PhVector2f preferredLayerSize() const override { return {480.0f, 140.0f}; }
  void onUpdateContent() override;

protected:
  void pointed(const PhLayerPointer &pointer) override;
  void onStop() override;
  PhVariant told() const override;
  void paint(PhPanelPainter &painter, const PhVector2f &size) const override;

private:
  void mark(double start, double end);
  void view(double start, double end);
};
