#pragma once

#include "common/PhEditorApi.hpp"
#include "timeline/PhMotionPresets.hpp"
#include "timeline/PhMotionSteps.hpp"
#include <math/PhTween.hpp>
#include <math/PhVector.hpp>
#include <scene/composite/components/PhTextAnimatorLayerComponent.hpp>

#include <memory>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

class PhObject;
class PhScene;
class PhTextLayerComponent;
class PhTimeline;

// Motions of a text one letter, word or line after the other. Each is a Text
// Animator beside the Text, set up for it, and two keys that take it from its
// beginning to its end: what it does is changed there, and when by the keys.
namespace PhTextMotions {

using Animator = PhTextAnimatorLayerComponent;
using Kind = PhMotionPresets::Kind;

struct Motion {
  const char *id;
  const char *name;
  Kind kind;
  // Seconds a letter takes, and how long after the one before it begins. Words
  // and lines leave each other more time.
  double each;
  double after;
  PhTweenEasing easing;
  // Where it is and what it looks like when it is not in its place, or at the
  // height of what it does there: lengths in times the size of the font.
  PhVector2f position{0.0f, 0.0f};
  float rotation = 0.0f;
  float scale = 1.0f;
  float opacity = 1.0f;
  float spacing = 0.0f;
  float drawn = 1.0f;
  Animator::DrawnFrom drawnFrom = Animator::DrawnFrom::Start;
  bool masked = false;
  bool recolors = false;
  Animator::Order order = Animator::Order::Forward;
  // Of letters only, the spaces between them with a turn of their own.
  bool types = false;
};

// A long text does not take longer than this, or than so much typed.
inline constexpr double kLongest = 2.5;
inline constexpr double kLongestTyped = 10.0;

PH_EDITOR_API std::span<const Motion> all();
PH_EDITOR_API const Motion *find(std::string_view id);

// The Text on the layer that is, or that has, `object`; null when there is
// none.
PH_EDITOR_API PhTextLayerComponent *textOf(PhObject &object);
// Whether it is anything else than a motion of all of the text at once. The
// words of a Japanese one are its phrases.
PH_EDITOR_API bool takes(const PhTextLayerComponent &text, const Motion &motion,
                         Animator::Unit unit);
// How many of them there are in it.
int countOf(const PhTextLayerComponent &text, Animator::Unit unit);
// What goes for that in this text: its phrases for the words of one that has no
// spaces between them.
Animator::Unit unitIn(const PhTextLayerComponent &text, Animator::Unit unit);
// How a component of a text is keyed, if it is a Text Animator; and what the
// tracks of these motions are called.
std::optional<PhMotionSteps::Keyed> keyedOf(const PhComponent &component);
std::vector<const char *> names();
// The same for a Text Counter.
std::optional<PhMotionSteps::Keyed> countedOf(const PhComponent &component);

// The animator for it, not on a layer yet and as it is before it begins, and
// what of it is keyed: from one value to another.
struct Setup {
  std::shared_ptr<Animator> animator;
  std::string path;
  double from = 0.0;
  double to = 1.0;
  double seconds = 0.0;
};
PH_EDITOR_API Setup setupOf(const Motion &motion, Animator::Unit unit,
                            const PhTextLayerComponent &text);

using PhMotionSteps::join;
using PhMotionSteps::Mover;

// The motion for each of the objects that takes it, keyed at `time` of what
// `owner` plays. Where one of its kind begins there or is under way, this one
// takes its place.
using PhMotionSteps::Placed;
PH_EDITOR_API Placed placed(PhScene &scene, PhObject *owner,
                            const std::vector<std::string> &objectIds,
                            const Motion &motion, Animator::Unit unit,
                            double time, const std::string &name);

// The numbers in a text, as they are written there.
PH_EDITOR_API std::vector<std::string>
numbersOf(const PhTextLayerComponent &text);
// The same for one of them, the first being 1, or with 0 for each: from 0 to
// what is written, by a Text Counter beside the Text.
PH_EDITOR_API Placed countedUp(PhScene &scene, PhObject *owner,
                               const std::vector<std::string> &objectIds,
                               int number, double time,
                               const std::string &name);

} // namespace PhTextMotions
