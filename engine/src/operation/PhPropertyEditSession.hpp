#pragma once

#include "PhApi.hpp"
#include "PhRef.hpp"
#include "PhVariant.hpp"
#include <functional>
#include <string>

class PhObject;
class PhCommandServer;

// Coalesces a continuous property-edit gesture (typing, drag, wheel burst)
// into a single undo command: between begin() and end() values apply live via
// reflection without emitting commands, and end() emits one old->new
// PhSetPropertyCommand. Outside a gesture apply() emits a discrete command.
// begin/end are reference-counted so overlapping gestures (focus + wheel)
// coalesce rather than tearing each other down.
class PH_API PhPropertyEditSession {
public:
  using ApplyCallback = std::function<void(PhObject *)>;

  void begin();
  void end(PhCommandServer *cs);
  void apply(PhCommandServer *cs, PhObject *target, std::string name,
             PhVariant value, ApplyCallback afterApply = {});
  bool active() const { return _active; }

  // Reflection-driven direct access (resolves nested properties).
  static void applyDirect(PhObject *target, const std::string &name,
                          const PhVariant &value);
  static PhVariant read(PhObject *target, const std::string &name);

private:
  void flush(PhCommandServer *cs);

  int _depth = 0;
  bool _active = false;
  bool _captured = false;
  PhRef<PhObject> _target;
  std::string _property;
  PhVariant _oldValue;
  PhVariant _newValue;
  ApplyCallback _afterApply;
};
