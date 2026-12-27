#pragma once

#include "animation/PhAnimationPlayer.hpp"
#include "asset/PhAssetMeta.hpp"
#include "core/PhRef.hpp"
#include "core/PhSignal.hpp"
#include "reflection/PhApi.hpp"
#include "reflection/PhReflection.hpp"
#include "resource/animation/PhAnimationResource.hpp"
#include "scene/PhSceneMeta.hpp"
#include "scene/PhSceneNode.hpp"

#include <map>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

struct PhAnimationFinished {
  std::string clip; // its name
};

/**
 * @brief What an Animation component is, on any kind of node
 *
 * Plays animation clips on its node and what is under it: `clip`, the one it
 * is set to, and any of `clips` by name, going over from one to the next. When
 * to play which is somebody else's to say -- a script, a graph's State Machine.
 * A blend space is played as a clip is, at `blendPosition`.
 *
 * A clip names what it moves from here (PhAnimationBinding): "Body/Head" is a
 * node below, "Body/Head#RendererComponent" that node's component of the type,
 * nothing at all the node itself.
 */
class PH_API PhAnimationHost {
public:
  using Clip = std::shared_ptr<PhAnimationResource>;

  virtual ~PhAnimationHost();

  // The one that `object` is, or that is on the node it is; null for another.
  static PhAnimationHost *of(PhObject *object);

  PhRef<PhAnimationResource> clip() const {
    return PhRef<PhAnimationResource>(_clip);
  }
  void setClip(PhRef<PhAnimationResource> clip);
  std::vector<Clip> clips() const { return _clips; }
  void setClips(std::vector<Clip> clips);
  // `clip` and then the others of `clips`, each once and none missing.
  std::vector<Clip> playableClips() const;

  bool autoPlay() const { return _autoPlay; }
  void setAutoPlay(bool autoPlay);
  double speed() const { return _player.speed(); }
  void setSpeed(double speed);
  double fade() const { return _fade; }
  void setFade(double seconds);
  // Where it is in a blend space.
  const PhVector2f &blendPosition() const { return _blendPosition; }
  void setBlendPosition(const PhVector2f &position);

  bool playing() const { return _player.playing(); }
  // The one that plays, or is stopped or paused in.
  const Clip &current() const { return _current; }
  std::string playingClip() const;
  double time() const { return _player.time(); }
  // Shown there by the next update.
  void setTime(double time);
  double length() const { return _player.duration(); }

  void play();
  void pause();
  // Back to the beginning of `clip`.
  void stop();
  // Goes over to one of `playableClips` by its name (or id) in `fade` seconds;
  // less than none is the component's own. False when there is none of the
  // name.
  bool playClip(const std::string &name, double fade = -1.0);
  // Stands at the beginning of `clip`, which need not be one of its own: what
  // an editor does to key it here. Until it is stopped, or started.
  void show(Clip clip);
  // Writes what the clip has at the playhead now (a scrub, a test).
  void evaluateNow();
  // Has it play these in the place of what it would: each over the one before,
  // with so much of a say, and all over what it plays by itself -- or, when it
  // plays nothing, over how things were without. Only up to its next update:
  // who directs it (a timeline) does so each time. What it plays by itself goes
  // on underneath.
  struct Directed {
    Clip clip;
    double time = 0.0;
    double weight = 1.0;
  };
  void direct(const std::vector<Directed> &played,
              const PhAnimationPlayer::Write &write);
  // That one of `playableClips`, by its id or name.
  Clip findPlayable(const std::string &name) const;
  // Tells `write` what its clip has at `time` instead (PhAnimationPreview).
  void sample(double time, const PhAnimationPlayer::Write &write);

  PhSignal<PhAnimationFinished> &finished() { return _finished; }

  // Finds what the paths of its clips name.
  PhAnimationNodeFinder nodeFinder() const;
  // The path that finds `object` from here; none when there is no such path:
  // it is elsewhere, or another of its name comes before it.
  std::optional<std::string> pathOf(const PhObject &object) const;
  // Whether one of its clips has keys for a property of `object`.
  bool animates(const PhObject &object, std::string_view property) const;

  virtual PhSceneNode *animatedNode() const = 0;

protected:
  virtual void notifyChanged(std::string_view property) = 0;

  void start();
  void step(double deltaTime);

private:
  void changeTo(const Clip &clip, double fade);
  // Takes up an edit of the clip that plays. True when there was one.
  bool refresh();
  // What was there before it was directed.
  PhVariant withoutIt(const PhAnimationTrack &track,
                      const PhAnimationBinding &binding);

  PhAnimationPlayer _player;
  Clip _clip;
  std::vector<Clip> _clips;
  Clip _current;
  double _fade = 0.0;
  PhVector2f _blendPosition{0.0f, 0.0f};
  bool _autoPlay = true;
  // The playhead was put somewhere, and nothing is written there yet.
  bool _isPlaced = false;
  bool _isDirected = false;                  // since the last update
  std::map<std::string, PhVariant> _without; // by path
  PhSignal<PhAnimationFinished> _finished;
};

// The component, on the component base of one kind of node.
template <typename Base>
class PhAnimationHostOf : public Base, public PhAnimationHost {
public:
  using Base::Base;

  PhSceneNode *animatedNode() const override { return this->ownerNode(); }

protected:
  void notifyChanged(std::string_view property) override {
    this->notifyPropertyChanged(property);
  }
  void onStart() override {
    Base::onStart();
    start();
  }
  void onStop() override {
    stop();
    Base::onStop();
  }
  void onUpdate(double deltaTime) override {
    Base::onUpdate(deltaTime);
    step(deltaTime);
  }
};

// What it has in common, on the type of one kind.
template <typename T> void phRegisterAnimationHost(PhType<T> &type) {
  type.typeMeta(PhMeta::Description,
                "Plays animation clips on this node and what is under it. For "
                "what goes on across a scene there is the Timeline.")
      .property("clip", &T::clip, &T::setClip)
      .meta(PhMeta::NewAsset, "AnimationClipResource")
      .meta(PhMeta::Description,
            "What it plays. Its keys are edited in the Timeline panel.")
      .property("clips", &T::clips, &T::setClips)
      .meta(PhMeta::Label, "More Clips")
      .meta(PhMeta::Description,
            "Others that `playClip` can go over to by name.")
      .property("autoPlay", &T::autoPlay, &T::setAutoPlay)
      .meta(PhMeta::Description, "Play as the scene starts.")
      .property("speed", &T::speed, &T::setSpeed)
      .meta(PhMeta::Description, "Below 0 it plays backwards.")
      .property("fade", &T::fade, &T::setFade)
      .meta(PhMeta::Unit, "s")
      .meta(PhMeta::Min, 0.0)
      .meta(PhMeta::Description, "How long it takes from one clip to another.")
      .property("blendPosition", &T::blendPosition, &T::setBlendPosition)
      .meta(PhMeta::Description,
            "Where in a Blend Space it is, when that is what it plays.")
      .readOnlyProperty("playing", &T::playing)
      .meta(PhMeta::Transient)
      .readOnlyProperty("playingClip", &T::playingClip)
      .meta(PhMeta::Transient)
      .meta(PhMeta::Description, "The name of the clip it is at.")
      .property("time", &T::time, &T::setTime)
      .meta(PhMeta::Unit, "s")
      .meta(PhMeta::Transient)
      .meta(PhMeta::Description, "Where in the clip it is.")
      .readOnlyProperty("length", &T::length)
      .meta(PhMeta::Unit, "s")
      .meta(PhMeta::Transient)
      .meta(PhMeta::Description, "How long the clip it is at plays.")
      .signal("finished", &T::finished)
      .method("play", &T::play)
      .meta(PhMeta::ComponentAction, "Play")
      .method("pause", &T::pause)
      .meta(PhMeta::ComponentAction, "Pause")
      .method("stop", &T::stop)
      .meta(PhMeta::ComponentAction, "Stop")
      .meta(PhMeta::Description, "Back to the beginning of `clip`.")
      .method("playClip", &T::playClip)
      .params({"name", "fade"})
      .defaults({-1.0})
      .meta(PhMeta::Description,
            "Go over to `clip` or one of `clips` by its name, in so many "
            "seconds; less than 0 is `fade`. False when none has the name.");
}
