#include "command/property/PhSetExpressionCommand.hpp"

#include "core/PhNode.hpp"
#include "core/PhObject.hpp"
#include "expression/PhExpressionNames.hpp"
#include "expression/PhObjectExpressions.hpp"
#include "graph/PhGraphNode.hpp"
#include "reflection/PhReflection.hpp"
#include "scene/PhComponent.hpp"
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
}

void PhSetExpressionCommand::execute() {
  if (auto *target = _target.get())
    PhObjectExpressions::set(*target, _key, _text);
}

void PhSetExpressionCommand::undo() {
  if (auto *target = _target.get())
    PhObjectExpressions::setTexts(*target, _before);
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
  return _text.empty() ? std::string()
                       : PhObjectExpressions::whyNot(*target, _key);
}

std::string PhSetExpressionCommand::name() const {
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
                "property, or one number of it: \"position.x\". No text takes "
                "it away.")
      .base<PhCommand>()
      .constructor<PhObject *, std::string, std::string>()
      .params({"target", "key", "text"});
}
