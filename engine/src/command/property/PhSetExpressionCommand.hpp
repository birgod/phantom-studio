#pragma once

#include "command/PhCommand.hpp"
#include "core/PhRef.hpp"
#include "reflection/PhApi.hpp"
#include "reflection/PhVariant.hpp"

#include <string>

class PhObject;

// Gives a property, or one number of it ("position.x"), an expression
// (PhObjectExpressions), or takes it away when the text is empty. Objects are
// written by name, "@Slider.value", and kept by id. "<-> @Slider.value" links
// the two: the property then has the Slider's value, and undoing gives it its
// own back.
class PH_API PhSetExpressionCommand : public PhCommand {
  PhRef<PhObject> _target;
  std::string _key;
  std::string _text;
  // Every expression of the object: setting one may replace others.
  PhVariant _before;
  // Of the property, for one that is linked.
  PhVariant _valueBefore;

public:
  PhSetExpressionCommand(PhObject *target, std::string key, std::string text);

  void execute() override;
  void undo() override;
  std::string whyNot() const override;
  std::string name() const override;
};
