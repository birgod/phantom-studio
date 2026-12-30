#include "command/property/PhSetExpressionCommand.hpp"

#include "command/property/PhPropertyEditSession.hpp"
#include "core/PhNode.hpp"
#include "core/PhObject.hpp"
#include "expression/PhExpressionNames.hpp"
#include "expression/PhObjectExpressions.hpp"
#include "graph/PhGraphNode.hpp"
#include "reflection/PhReflection.hpp"
#include "scene/PhComponent.hpp"
#include "scene/PhPartHolder.hpp"
#include "scene/PhSceneNode.hpp"

#include <format>

PhSetExpressionCommand::PhSetExpressionCommand(PhObject *target,
                                               std::string key,
                                               std::string text)
    : _target(target), _key(std::move(key)), _text(std::move(text)) {
  if (!target)
    return;
  _before = PhObjectExpressions::texts(*target);
  _text = PhExpressionNames(*target).stored(_text);
  if (PhObjectExpressions::linkedTo(_text)) {
    void *at = target;
    auto *type = target->typeInfo();
    if (const auto *property =
            type ? type->resolveProperty(
                       PhObjectExpressions::Target(_key).property, at, &at)
                 : nullptr)
      _valueBefore = PhObjectExpressions::savedValue(*target, *property,
                                                     property->getValue(at));
  }
}

void PhSetExpressionCommand::execute() {
  if (auto *target = _target.get()) {
    PhPartHolder::expectEdit(*target);
    PhObjectExpressions::set(*target, _key, _text);
  }
}

void PhSetExpressionCommand::undo() {
  auto *target = _target.get();
  if (!target)
    return;
  PhObjectExpressions::setTexts(*target, _before);
  if (_valueBefore.isValid())
    PhPropertyEditSession::applyDirect(
        target, PhObjectExpressions::Target(_key).property, _valueBefore);
}

std::string PhSetExpressionCommand::whyNot() const {
  const auto *target = _target.get();
  if (!target)
    return "no such object";
  if (!dynamic_cast<const PhSceneNode *>(target) &&
      !dynamic_cast<const PhComponent *>(target) &&
      !dynamic_cast<const PhGraphNode *>(target))
    return "only the objects of a scene and the nodes of a graph can have "
           "expressions";
  const std::string property = PhObjectExpressions::Target(_key).property;
  if (dynamic_cast<const PhNode *>(target)->isPropertyLocked(property))
    return std::format("{} is locked", property);
  if (_text.empty())
    return {};
  if (const auto linked = PhObjectExpressions::linkedTo(_text)) {
    const PhExpression expression(*linked);
    if (const auto *to = expression.onlyReference();
        to && to->byId && to->object == target->id() &&
        to->property == property &&
        (to->parts & PhObjectExpressions::Target(_key).parts()))
      return "a property cannot be linked to itself";
  }
  return PhObjectExpressions::whyNot(*target, _key);
}

std::string PhSetExpressionCommand::name() const {
  if (PhObjectExpressions::linkedTo(_text))
    return std::format("Link {}", _key);
  return std::format("{} the Expression of {}",
                     _text.empty() ? "Remove" : "Set", _key);
}

PH_REGISTRATION {
  PhType<PhSetExpressionCommand>("SetExpressionCommand")
      .module("Command")
      .typeMeta(PhMeta::Category, "Property")
      .typeMeta(PhMeta::Description,
                "Works a property out from a formula while the scene plays: "
                "\"sin(time * 2)\", \"@Slider.value * 100\". The key is the "
                "property, or one number of it: \"position.x\". "
                "\"<-> @Slider.value\" links the two instead: they are one "
                "value, whichever of them is changed, also while nothing "
                "plays. \"~> @Faders.cc21\" leaves the value there is until "
                "the formula comes to another one, and \"|> @Faders.cc21\" "
                "until it passes that value; whoever sets the property then "
                "has it again. No text takes any of them away.")
      .base<PhCommand>()
      .constructor<PhObject *, std::string, std::string>()
      .params({"target", "key", "text"});
}
