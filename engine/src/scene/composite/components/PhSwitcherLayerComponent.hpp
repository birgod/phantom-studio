#pragma once

#include "core/PhColor.hpp"
#include "core/PhRef.hpp"
#include "math/PhTween.hpp"
#include "reflection/PhApi.hpp"
#include "render/PhTransition.hpp"
#include "scene/composite/PhLayerComponent.hpp"

#include <memory>

class PhTextureResource;

/**
 * @brief Shows one of its node's children, and changes which with a transition
 *
 * The children are the choices -- a movie, a text, a canvas source, a group of
 * layers -- and `index` says which one is shown. The others are inactive in
 * hierarchy: not drawn, not updated, their movies paused. What changes is the
 * branch, not its content, so a movie can give way to a title as easily as to
 * another movie.
 *
 * Between transitions the chosen child is drawn directly, as if the switcher
 * were not there. During one, both branches are drawn into textures the size of
 * this node and mixed; content reaching outside the node is clipped for that
 * time, and a blend mode inside a branch (additive, multiply) blends with the
 * branch rather than with what is under the switcher.
 */
class PH_API PhSwitcherLayerComponent : public PhLayerComponent {
private:
  struct Impl;
  std::unique_ptr<Impl> _impl;

  void select(int index, bool restart);

public:
  PhSwitcherLayerComponent();
  ~PhSwitcherLayerComponent() override;

  PhSwitcherLayerComponent(const PhSwitcherLayerComponent &) = delete;
  PhSwitcherLayerComponent &
  operator=(const PhSwitcherLayerComponent &) = delete;

  // Which child is shown, counting from the top of the outliner. Outside the
  // children, none is.
  void setIndex(int index);
  int index() const;
  // The same for one of the children, which goes on from where it is whatever
  // restartOnSelect says: whoever asks has it where it should be. Nothing for
  // a layer that is no child.
  void show(const PhLayer &child);

  void setTransition(PhTransition transition);
  PhTransition transition() const;
  void setDuration(double seconds);
  double duration() const;
  void setEasing(PhTweenEasing easing);
  PhTweenEasing easing() const;

  // Which way a Wipe, a Slide or a Push goes, in degrees counterclockwise from
  // the right.
  void setAngle(float degrees);
  float angle() const;
  // How wide the edge is that goes over the picture, from 0 to 1: all of it.
  void setSoftness(float softness);
  float softness() const;
  // What would change last changes first: an Iris closes.
  void setReverse(bool reverse);
  bool reverse() const;
  // How wide what a Dissolve changes at once is, in pixels.
  void setGrain(float pixels);
  float grain() const;
  // Of Tiles.
  void setTiles(int down);
  int tiles() const;
  // What a Dip goes through.
  void setColor(const PhColor &color);
  PhColor color() const;
  // What a Pattern follows, from its darkest places to its brightest.
  void setPattern(PhRef<PhTextureResource> pattern);
  PhRef<PhTextureResource> pattern() const;
  // Which of these the transition has, for the panel.
  bool hasAngle() const;
  bool hasEdge() const;
  bool hasReverse() const;

  // Whether a child starts over when it is chosen, or carries on from where it
  // was when it was last put away.
  void setRestartOnSelect(bool restart);
  bool restartOnSelect() const;

  bool isTransitioning() const;
  double progress() const; // 0..1 through the transition, before easing

  // The child that is shown, or the one coming in during a transition.
  PhLayer *selectedChild() const;

  // The layers inside are the size of what they switch between.
  PhVector2f preferredLayerSize() const override;

  bool choosesChildren() const override { return true; }
  bool showsChild(const PhSceneNode &child) const override;
  bool drawsChildren() const override;
  void renderOffscreen2d(PhGpuCommandBuffer &cb) override;
  bool draws2d() const override { return true; }
  void render2d(PhGpuCommandBuffer &cb, const PhMatrix4f &ortho,
                PhGpuTextureFormat colorFormat) override;

  // A transition moves on its own, playing or not.
  bool hasLiveContent() const override;
  void onUpdateContent() override;

  void onStop() override;

  // Advances the transition by `seconds`. What onUpdateContent() does with the
  // time since the last step; public so the clock can be driven in tests.
  void advance(double seconds);
};
