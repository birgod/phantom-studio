#pragma once

#include "reflection/PhApi.hpp"
#include "reflection/PhVariant.hpp"

#include <optional>
#include <string>
#include <string_view>
#include <vector>

class PhScene;

// One value of a show, by name, as a person writes it: "Lamp.intensity = 3".
//
// The name is as in an expression (PhExpressionNames), with the @ or without:
//
//   Lamp.intensity              a property of an object, or of its components
//   Lamp#LightComponent3d.color of that component of it
//   Left/Lamp.position.y        one of its numbers; which Lamp, by what it is
//   in Tree.values[height]         one entry of a property that is a list by
//   names Show.brightness             a variable of a Variables asset
//   Materials/Red.baseColor     a property of an asset, by its name or its path
//
// The value is a number, true or false, a list in brackets for a vector or a
// colour, #rrggbb, a choice by its name, an asset by its name or path, or text,
// in quotes or not.
struct PH_API PhNamedValue {
  std::string name;
  std::string value;

  // At the first = that is not in quotes; nothing without one, or without a
  // name before it.
  static std::optional<PhNamedValue> from(std::string_view text);
  bool operator==(const PhNamedValue &) const = default;
};

// Values given to a show that was opened, for this run of it alone: nothing is
// saved, and nothing is there to undo it.
class PH_API PhNamedValues {
public:
  // Looked for in the scenes, in their order, and then among the assets. Why it
  // was not set; empty when it was. On the thread of the scenes.
  std::string set(const std::vector<PhScene *> &scenes,
                  const PhNamedValue &value);
  // The same without setting it.
  static std::string whyNot(const std::vector<PhScene *> &scenes,
                            const PhNamedValue &value);

private:
  // The assets that were changed: closed, they would be read anew.
  std::vector<PhVariant> _kept;
};
