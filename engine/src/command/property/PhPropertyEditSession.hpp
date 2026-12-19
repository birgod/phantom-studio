#pragma once

#include "core/PhRef.hpp"
#include "reflection/PhApi.hpp"
#include "reflection/PhVariant.hpp"

#include <functional>
#include <string>
#include <vector>

class PhObject;
class PhCommandServer;

// Coalesces a continuous property-edit gesture (typing, drag, wheel burst)
// into a single undo step: between begin() and end() values apply live via
// reflection without emitting commands, and end() emits one old->new
// PhSetPropertyCommand for each target and property the gesture touched, as
// one group -- a gesture on a multi-selection writes every selected object.
// Outside a gesture apply() emits a discrete command. begin/end are
// reference-counted so overlapping gestures (focus + wheel) coalesce rather
// than tearing each other down.
class PH_API PhPropertyEditSession {
public:
  using ApplyCallback = std::function<void(PhObject *)>;

  void begin();
  void end(PhCommandServer *cs);
  void apply(PhCommandServer *cs, PhObject *target, std::string name,
             PhVariant value, ApplyCallback afterApply = {});
  bool active() const { return _active; }

  // Reflection-driven direct access (resolves nested properties). False when
  // the property does not take the value, and the object is as it was.
  static bool applyDirect(PhObject *target, const std::string &name,
                          const PhVariant &value);
  static PhVariant read(PhObject *target, const std::string &name);

private:
  void flush(PhCommandServer *cs);

  // What the gesture changed: each target and property once, with the value
  // it had when the gesture first reached it.
  struct Captured {
    PhRef<PhObject> target;
    std::string property;
    PhVariant oldValue;
    PhVariant newValue;
    ApplyCallback afterApply;
  };

  int _depth = 0;
  bool _active = false;
  std::vector<Captured> _captured;
};
