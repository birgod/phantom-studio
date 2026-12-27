#include "command/component/PhResetModelPartsCommand.hpp"

#include "reflection/PhReflection.hpp"
#include "scene/3d/components/PhModelComponent3d.hpp"
#include "scene/PhPartHolder.hpp"
#include "scene/PhSceneNode.hpp"
#include "scene/PhSceneNodeArchive.hpp"

PhResetModelPartsCommand::PhResetModelPartsCommand(PhSceneNode *node) {
  if (!node)
    return;
  _isAll = !node->hasFlag(PhNodeFlag::OfModel);
  _part = PhRef<PhSceneNode>(node);
  _model = PhRef<PhModelComponent3d>(
      _isAll ? dynamic_cast<PhModelComponent3d *>(PhPartHolder::of(*node))
             : PhModelComponent3d::of(*node));
}

void PhResetModelPartsCommand::execute() {
  PhModelComponent3d *model = _model.get();
  const PhSceneNode *part = _part.get();
  if (!model || !part)
    return;
  _known.clear();
  _before =
      model->saveParts(PhSceneNodeArchive::resolver(nullptr, nullptr, &_known));
  model->resetParts(_isAll ? nullptr : part);
}

void PhResetModelPartsCommand::undo() {
  PhModelComponent3d *model = _model.get();
  if (!model)
    return;
  const auto refs =
      PhSceneNodeArchive::resolver(nullptr, nullptr, nullptr, &_known);
  model->loadParts(_before.isNull() ? nullptr : &_before, refs);
  refs.runDeferred();
}

PH_REGISTRATION {
  PhType<PhResetModelPartsCommand>("ResetModelPartsCommand")
      .module("Command")
      .typeMeta(PhMeta::Category, "Component")
      .base<PhCommand>()
      .constructor<PhSceneNode *>()
      .params({"node"})
      .typeMeta(PhMeta::Description,
                "Makes a part of a model used as one part what the file has it "
                "be, or all of them for the node the model is on.");
}
