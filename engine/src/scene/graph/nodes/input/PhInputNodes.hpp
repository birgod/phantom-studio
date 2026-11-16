#pragma once

#include "input/PhInput.hpp"
#include "reflection/PhApi.hpp"
#include "scene/graph/PhGraphNode.hpp"
#include "scene/graph/nodes/device/PhSensorNode.hpp"

#include <memory>
#include <string>

// The nodes that read input: keys, the mouse, gamepads. Each reads every edge
// since its last step (PhInputServer keeps them numbered, a gamepad asset
// keeps them as samples), so a tap shorter than a step still fires.

// Keyboard: one key, or any key. "down" is whether it is held; "pressed" and
// "released" fire on the step an edge arrived; "key" is the last key pressed,
// by name ("Space", "A", "ArrowUp"), for wiring into a Lookup or a Compare.
//
// "scope" says which keys it hears: those typed at a view that has the input
// (View), at the application while it is in front and not in a text field
// (Application), or anywhere on the machine (System, with global input on --
// otherwise the same as Application).
class PH_API PhKeyboardNode : public PhGraphNode {
private:
  struct Impl;
  std::unique_ptr<Impl> _impl;

public:
  PhKeyboardNode();
  ~PhKeyboardNode() override;

  PhKey key() const;
  void setKey(PhKey key);
  PhInputScope scope() const;
  void setScope(PhInputScope scope);
  // System only: the keyboard, by name; empty is any.
  const std::string &device() const;
  void setDevice(const std::string &device);
  std::string getDeviceListStr() const;

  void process() override;

protected:
  void onStart() override;
};

// Mouse: one button's edges and the pointer's movement. "position" is where
// it is when the source can say -- over an output window, the pixels of the
// canvas under it; over a captured view, the view's pixels; otherwise the
// desktop's -- and "surface" what that is ("<scene>/<canvas>", "<scene>").
// "delta" and "wheel" are how far it moved and turned this step.
class PH_API PhMouseNode : public PhGraphNode {
private:
  struct Impl;
  std::unique_ptr<Impl> _impl;

public:
  PhMouseNode();
  ~PhMouseNode() override;

  PhMouseButton button() const;
  void setButton(PhMouseButton button);
  PhInputScope scope() const;
  void setScope(PhInputScope scope);
  const std::string &device() const;
  void setDevice(const std::string &device);
  std::string getDeviceListStr() const;

  void process() override;

protected:
  void onStart() override;
};

// Gamepad: a gamepad asset's sticks and triggers, after its dead zones.
class PH_API PhGamepadNode : public PhSensorNode {
private:
  struct Impl;
  std::unique_ptr<Impl> _impl;

public:
  PhGamepadNode();
  ~PhGamepadNode() override;
  void process() override;
};

// Gamepad Button: one button of a gamepad asset. "value" is how far a trigger
// is pulled (0..1); other buttons are 0 or 1.
class PH_API PhGamepadButtonNode : public PhSensorNode {
private:
  struct Impl;
  std::unique_ptr<Impl> _impl;

public:
  PhGamepadButtonNode();
  ~PhGamepadButtonNode() override;

  PhGamepadButton button() const;
  void setButton(PhGamepadButton button);

  void process() override;
};
