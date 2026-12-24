#pragma once

#include "math/PhTween.hpp"
#include "reflection/PhApi.hpp"
#include "reflection/PhVariant.hpp"
#include "resource/PhResource.hpp"

#include <cstdint>
#include <memory>
#include <string>
#include <vector>

// Values that belong to no scene and are there for all of them: the level of
// the show, the colour of the evening, which part it is in. Graphs read and set
// them (Get Variable, Set Variable), an expression reads one as
// "@Show.brightness", by the name of the asset.
//
// A line of `variables` declares one, the way a Graph Input does:
//
//   brightness (number 0..1) = 0.5: of everything
//   tint (color) = [1, 0.8, 0.6]
//   scene (text) = "intro"
//
// What is saved is what each starts with. What it is set to while scenes play
// is only this run's: nothing is to be saved for it, and when the last scene
// stops all of them are back at their start (`resetWhenStopped`).
//
// Its values are read and set from any thread.
class PH_API PhVariablesResource
    : public PhResource,
      public std::enable_shared_from_this<PhVariablesResource> {
private:
  struct Impl;
  std::unique_ptr<Impl> _impl;

public:
  PhVariablesResource();
  ~PhVariablesResource() override;

  std::vector<std::string> variables() const;
  void setVariables(const std::vector<std::string> &lines);
  // What the variables start with where it is not what their line says: an
  // object by their names. A vector or a colour is a list of its numbers.
  PhVariant values() const;
  void setValues(const PhVariant &values);
  bool resetWhenStopped() const;
  void setResetWhenStopped(bool reset);
  // Whether the machines of a show (PhShowGroup) have the same values, those of
  // the one that leads, or each its own.
  bool sharedInShow() const;
  void setSharedInShow(bool shared);
  // The names of those that do not go through what lies between two values as
  // they fade: they switch as it starts, as a text does anyway, or as it ends.
  std::vector<std::string> switchAtStart() const;
  void setSwitchAtStart(const std::vector<std::string> &names);
  std::vector<std::string> switchAtEnd() const;
  void setSwitchAtEnd(const std::vector<std::string> &names);

  // The variables: a list of {name, type, description, default, min, max}.
  PhVariant parameters() const;
  // One per line, for a dropdown.
  std::string variableOptions() const;
  std::vector<std::string> names() const;
  bool has(const std::string &name) const;
  // The type of its pin ("number", "color"); empty for none of that name.
  std::string typeOf(const std::string &name) const;
  // Whether something lies between two values of it: a number, a vector or a
  // colour that is not one of those that switch.
  bool mixes(const std::string &name) const;
  // `value` as the variable would have it, in its type and range; nothing when
  // it cannot be that.
  PhVariant accepted(const std::string &name, const PhVariant &value) const;
  // What it starts with; and all of them, as `values` has them.
  PhVariant startValue(const std::string &name) const;
  PhVariant startValues() const;

  // What it is now: a number as a double, a colour as a PhColor. Nothing for
  // none of that name.
  PhVariant value(const std::string &name) const;
  // From now on, until it is set again or reset. A number stays in its range.
  // No value is what it starts with. Throws std::invalid_argument for a name
  // there is none of, and for a value it cannot have.
  void setValue(const std::string &name, const PhVariant &value);
  // The same, getting there in `seconds`. What has nothing in between (a text,
  // a truth value) is there at once, or at the end (`switchAtEnd`).
  void fadeTo(const std::string &name, const PhVariant &value, double seconds,
              PhTweenEasing easing = PhTweenEasing::SmoothStep);
  // Those `values` names, all in step.
  void fadeAll(const PhVariant &values, double seconds,
               PhTweenEasing easing = PhTweenEasing::SmoothStep);
  // The same as setValue(), for a timeline: the machines of a show each play
  // their own, and set it at the same moment without telling each other.
  void animate(const std::string &name, const PhVariant &value);
  // Whether it is on its way to a value; without a name, whether any is.
  bool isFading(const std::string &name = {}) const;
  // All of them back at what they start with.
  void reset();

  // All as they are now, as `values` has them. Setting it sets those it names.
  PhVariant current() const;
  void setCurrent(const PhVariant &values);
  // Whether what they are now is this run's: a scene plays, or one was set.
  bool isLive() const;

  // One that was set in this run: all another machine needs to have the same.
  struct Setting {
    std::string name;
    PhVariant value; // as `values` has it, and so is `before`
    bool isAnimated = false;
    // On its way there from `before`, since `startNs` by PhHostClock.
    double seconds = 0.0;
    int64_t startNs = 0;
    PhTweenEasing easing = PhTweenEasing::Linear;
    bool switches = false;
    PhVariant before;
  };
  std::vector<Setting> settings() const;
  // From here on the values are those of a show's leader: these, and for all
  // others what they start with. Until letGo(), what anybody else sets is left
  // out, but for a timeline where the leader's does the same.
  void follow(const std::vector<Setting> &settings);
  void letGo();
  bool isFollowing() const;

  // Rises whenever the variable is set to something else, or starts with it.
  uint64_t changesOf(const std::string &name) const;
  // The same for all there are of all of these.
  static uint64_t changes();

  // Every one there is, and the one with this id; null for none.
  static std::vector<std::shared_ptr<PhVariablesResource>> all();
  static std::shared_ptr<PhVariablesResource> find(const std::string &id);

  // A scene starts, and stops, to play.
  static void sceneStarted();
  static void sceneStopped();
};
