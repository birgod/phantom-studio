#pragma once

#include "reflection/PhApi.hpp"
#include "reflection/PhVariant.hpp"

#include <functional>
#include <map>
#include <string>
#include <string_view>
#include <vector>

class PhObject;
class PhPropertyInfo;

// What the properties of an object are their own while something else is in
// them to be looked at: a clip shown at a time in a scene that stands still.
// Their own is what is saved and copied, what an edit is of, and what comes
// back.
//
// Told apart by what a file has: "eulerAngles" is a "rotation" and an
// "eulerHint" (PhMeta::SavedAs), and holding either holds both.
//
// Touched on the thread of the object it is on. PhAnimationPreview decides what
// is held and for how long.
class PH_API PhPreviewValues {
public:
  // The names `property` is held under.
  static std::vector<std::string> namesOf(const PhObject &object,
                                          std::string_view property);

  // What is there now is its own from here on; one held already stays.
  static void hold(PhObject &object, std::string_view property);
  static bool holds(const PhObject &object, std::string_view property);
  // Puts one of namesOf() back.
  static void letGo(PhObject &object, const std::string &name);

  // Both leave what is shown as it is.
  static PhVariant own(PhObject &object, const std::string &property);
  static bool setOwn(PhObject &object, const std::string &property,
                     const PhVariant &value);

  // What `as` is when `property` is `value`, of two names for the same thing: a
  // "rotation" as "eulerAngles".
  static PhVariant readAs(PhObject &object, const std::string &property,
                          const PhVariant &value, const std::string &as);

  // What a file gets for a property that now has the value `current`.
  static PhVariant savedValue(const PhObject &object,
                              const PhPropertyInfo &property,
                              PhVariant current);

private:
  // Runs `task` while the object is as it is on its own.
  static void onItsOwn(PhObject &object, const std::function<void()> &task);

  std::map<std::string, PhVariant, std::less<>> _own;
};
