#pragma once

#include "math/PhExpression.hpp"
#include "reflection/PhApi.hpp"

#include <memory>
#include <string>
#include <string_view>

class PhObject;

// Which object a name in an expression is, as seen from the object the
// expression is on: "@Slider.value" is the Slider of its own scene, or of its
// own graph, and otherwise that of another open scene.
//
// A name that several have needs what they are under in front of it,
// "@Left/Slider.value", or the name of the scene. The property is looked for on
// the object, then on its components: "@Lamp.intensity" is the intensity of the
// light on Lamp. "@Lamp#LightComponent3d.intensity" says which component.
//
// What no object is called may be a Variables asset (PhVariablesResource):
// "@Show.brightness" is the brightness of the one whose name is Show. Or a
// controller (PhControlDeviceResource): "@Faders.cc21".
class PH_API PhExpressionNames {
public:
  // Looks at the live objects around `owner`: on the thread of its scene.
  explicit PhExpressionNames(const PhObject &owner);
  // Looks at what the scenes last said of themselves (PhSceneBoard), from any
  // thread.
  explicit PhExpressionNames(const std::string &ownerId);
  ~PhExpressionNames();
  PhExpressionNames(const PhExpressionNames &) = delete;
  PhExpressionNames &operator=(const PhExpressionNames &) = delete;

  // The id of the object `reference` names, a component's when the property is
  // that one's. Empty with `error` set when there is none, or several.
  std::string find(const PhExpressionReference &reference,
                   std::string &error) const;

  // The expression with ids for names: "@[id].value". A name that is no
  // object's yet stays, and is looked for as the expression runs.
  std::string stored(std::string_view text) const;
  // The other way, as a person reads it: with the shortest name that is that
  // object's alone.
  std::string shown(std::string_view text) const;

private:
  struct World;
  struct Impl;
  std::unique_ptr<Impl> _impl;
};

// The object `property` is read from when `object` is named: itself, or the
// component of it that has the property. "self" on a component is also what
// the component is on. Null when nothing there has it.
PH_API PhObject *phPropertyHolder(PhObject &object,
                                  const PhExpressionReference &reference);
