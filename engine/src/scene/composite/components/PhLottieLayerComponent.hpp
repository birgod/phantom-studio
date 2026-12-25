#pragma once

#include "core/PhRef.hpp"
#include "core/PhTransportProvider.hpp"
#include "reflection/PhApi.hpp"
#include "reflection/PhVariant.hpp"
#include "scene/composite/PhLayerComponent.hpp"
#include "scene/composite/components/PhTextureProvider2d.hpp"

#include <memory>
#include <string>

class PhLottieResource;

/**
 * @brief Plays a Lottie animation (PhLottieResource) over its layer
 *
 * Its shapes are drawn anew at each moment, as large as the layer is on its
 * canvas: the edges stay sharp however it is scaled. The
 * PhRendererLayerComponent beside it shows the picture, with its tint and
 * blend, on a warp too.
 *
 * Played like any other content (PhTransport): by the scene, a timeline, or
 * its own buttons while the scene is stopped. Held still, whatever sets
 * `position` leads it: a fader, a sensor, a graph.
 *
 * Of a file with several animations (a .lottie), `clip` is the one that is
 * played.
 *
 * A `theme` of the file gives it other colours, or whatever else the file
 * leaves open.
 *
 * What its file leaves open (colours, texts, numbers, gradients, pictures) is
 * set by `values`, and one of the parts it names is all that is played with
 * `marker`.
 *
 * A file that says what it does when it is pointed at (a state machine) does
 * so while the scene plays, and then chooses itself what is played, how, and in
 * which theme: `clip`, `theme`, `marker`, `loop` and `playbackRate` are for
 * when none runs. Its `inputs` are how a panel, a sensor or a graph works it.
 * What it has to tell in turn (a custom event) is `customEvent`, and heard by a
 * graph's Control node, as it hears of a control on a panel.
 */
class PH_API PhLottieLayerComponent : public PhLayerComponent,
                                      public PhTextureProvider2d,
                                      public PhTransportProvider {
public:
  PhLottieLayerComponent();
  ~PhLottieLayerComponent() override;

  PhLottieLayerComponent(const PhLottieLayerComponent &) = delete;
  PhLottieLayerComponent &operator=(const PhLottieLayerComponent &) = delete;

  PhRef<PhLottieResource> animation() const;
  void setAnimation(PhRef<PhLottieResource> animation);

  // The one of the file's animations that has this name; the one the file shows
  // first if it is empty, or a name the file does not have. Another one begins
  // at its start, and plays if this one did.
  const std::string &clip() const;
  void setClip(const std::string &clip);
  std::string clipOptions() const;
  bool hasClips() const; // to choose from

  // One of the file's themes, by its id. The one it is meant to be shown with
  // if it is empty, or an id the file does not have; its own look, without any,
  // if it is PhLottieResource::File::kNoTheme. `values` go before a theme's.
  const std::string &theme() const;
  void setTheme(const std::string &theme);
  std::string themeOptions() const;
  bool hasThemes() const;

  // By the names the file gives them: a number, a list of them for a point or
  // a colour, a text, a gradient (PhGradient::toPlain), or the id of a texture
  // for a picture, which may be a live one. One left out has the file's own,
  // and one the file no longer has is kept, for when it does again.
  const PhVariant &values() const;
  void setValues(const PhVariant &values);
  void setValue(const std::string &name, const PhVariant &value);
  // What `values` can hold (PhLottieResource::File::parameters).
  PhVariant parameters() const;

  // How each picture in `values` is put where the file has its own, by the same
  // names: "Fit", "Fill" or "Stretch" (PhLottie::Fit). One left out is Fit.
  const PhVariant &pictureFits() const;
  void setPictureFits(const PhVariant &fits);
  void setPictureFit(const std::string &name, const std::string &fit);
  PhVariant pictureFitParameters() const; // what `pictureFits` can hold

  // Empty for all of it, as a name the file does not have is. Another one
  // begins at its start, and plays if this one did.
  const std::string &marker() const;
  void setMarker(const std::string &marker);
  std::string markerOptions() const;

  // One of the file's state machines, by its id. The one it is meant to have if
  // it is empty, or an id the file does not have; none runs with
  // PhLottieResource::kNone.
  const std::string &stateMachine() const;
  void setStateMachine(const std::string &machine);
  std::string stateMachineOptions() const;
  bool hasStateMachines() const;
  // What its inputs begin at, by their names: a number, a bool or a text. One
  // left out begins at what the file says. Set while it runs, they are set.
  const PhVariant &inputs() const;
  void setInputs(const PhVariant &inputs);
  PhVariant inputParameters() const; // what `inputs` can hold
  // Only while it runs, and not kept.
  void setInput(const std::string &name, const PhVariant &value);
  void fireInput(const std::string &name); // one that is an event
  // What it is at now. Null for none of that name.
  PhVariant input(const std::string &name) const;
  // The name of the state it is in. Empty while none runs.
  std::string state() const;
  const std::string &customEvent() const; // the last one it told

  bool isPlaying() const;
  void setPlaying(bool playing);
  bool loop() const;
  void setLoop(bool loop);
  double playbackRate() const;
  void setPlaybackRate(double rate);
  bool playOnStart() const;
  void setPlayOnStart(bool playOnStart);
  double position() const;
  double duration() const;

  void play();
  void pause();
  void stop();
  void seek(double seconds);
  // Also the one that is chosen already, from its start.
  void playMarker(const std::string &marker);

  PhTransport *transport() override;

  PhTextureResource *providedTexture() const override;
  // What makes the layer as large as the file says, and not as the picture
  // that was drawn of it.
  PhRectf wholeRect() const override;
  PhVector2f preferredLayerSize() const override;

  bool takesPointer() const override;
  bool takesHover() const override;
  void onPointer(const PhLayerPointer &pointer) override;

  bool hasLiveContent() const override;
  void onUpdateContent() override;
  void renderOffscreen2d(PhGpuCommandBuffer &cb) override;
  void onActiveInHierarchyChanged(bool active) override;
  void onRewind() override;
  void onUnload() override;
  void onStart() override;
  void onStop() override;
  void onUpdate(double deltaTime) override;

private:
  void tellOfFile();
  void tellChanges();

  struct Impl;
  std::unique_ptr<Impl> _impl;
};
